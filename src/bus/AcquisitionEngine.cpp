#include "bus/AcquisitionEngine.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <iostream>

#include "bus/Decode.h"

namespace {

const int     kReconnectAfterFailures = 3;      // 连续整轮失败达到该次数后重连
const int64_t kReconnectMinMs = 5000;           // 重连尝试最小间隔
const int64_t kReconnectMaxMs = 30000;          // 连续重连失败后的间隔上限
const int64_t kBlockBackoffMs[] = {2000, 5000, 15000, 60000};   // 块级失败退避
const std::size_t kBlockBackoffSteps =
    sizeof(kBlockBackoffMs) / sizeof(kBlockBackoffMs[0]);

int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

bool split_host_port(const std::string& text, std::string& host, int& port) {
    const std::size_t pos = text.rfind(':');
    if (pos == std::string::npos || pos == 0 || pos + 1 >= text.size()) return false;
    const std::string port_text = text.substr(pos + 1);
    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(port_text.c_str(), &end, 10);
    if (end == port_text.c_str() || *end != '\0' || errno == ERANGE) return false;
    if (value <= 0 || value > 65535) return false;
    host = text.substr(0, pos);
    port = static_cast<int>(value);
    return true;
}

} // namespace

AcquisitionEngine::AcquisitionEngine() = default;

AcquisitionEngine::~AcquisitionEngine() {
    stop();
}

bool AcquisitionEngine::start(const PortConfig& port, const CompiledTags& tags,
                              FrameCallback on_frame, std::string& error) {
    error.clear();
    if (running_) {
        error = "采集引擎已在运行";
        return false;
    }

    port_ = &port;
    tags_ = &tags;
    callback_ = std::move(on_frame);

    if (!build_plan(error)) return false;
    if (!open_client(error)) return false;

    frame_.points.assign(tags_->table.tags.size(), PointValue{});
    seq_ = 0;
    fail_streak_ = 0;
    reopen_pending_ = false;
    link_down_ = false;
    next_open_ms_ = 0;
    reopen_interval_ms_ = kReconnectMinMs;
    stop_requested_ = false;
    try {
        thread_ = std::thread(&AcquisitionEngine::run, this);
    } catch (...) {
        client_.close();
        error = "端口 " + port_->port_label + ": 采集线程创建失败";
        return false;
    }
    running_ = true;
    return true;
}

void AcquisitionEngine::stop() {
    if (!thread_.joinable()) {
        client_.close();
        return;
    }
    stop_requested_ = true;
    cv_.notify_all();
    thread_.join();
    running_ = false;
    client_.close();
}

bool AcquisitionEngine::build_plan(std::string& error) {
    plan_.clear();

    for (const auto& ch : port_->channels) {
        ChannelPlan channel;
        channel.slave_id = ch.slave_id;

        for (const auto& blk : ch.blocks) {
            BlockPlan block;
            block.block = &blk;

            for (const auto& reg : blk.registers) {
                RegGroup group;
                group.reg = &reg;
                group.word_offset = reg.offset;
                for (const auto& tag : tags_->table.tags) {
                    if (tag.channel_id == ch.id && tag.reg == &reg) {
                        group.tag_ids.push_back(tag.id);
                    }
                }
                if (!group.tag_ids.empty()) block.regs.push_back(std::move(group));
            }
            if (block.regs.empty()) continue;
            channel.blocks.push_back(std::move(block));
        }
        if (channel.blocks.empty()) continue;
        plan_.push_back(std::move(channel));
    }

    if (plan_.empty()) {
        error = "端口 " + port_->port_label + " 没有可采集的点位";
        return false;
    }
    return true;
}

bool AcquisitionEngine::open_client(std::string& error) {
    // 初始从站地址只是占位，首轮轮询前会按通道 set_slave_id
    if (port_->port_settings == "tcp") {
        std::string host;
        int tcp_port = 0;
        if (!split_host_port(port_->port_name, host, tcp_port)) {
            error = "端口 " + port_->port_label + ": TCP 地址非法 '" + port_->port_name + "'";
            return false;
        }
        if (!client_.open_tcp(host, tcp_port, 0xFF)) {
            error = "端口 " + port_->port_label + ": " + client_.get_error();
            return false;
        }
    } else {
        SerialSettings settings;
        if (!ModbusClient::parse_serial_settings(port_->port_settings, settings)) {
            error = "端口 " + port_->port_label + ": " + settings.error;
            return false;
        }
        if (!client_.open_rtu(port_->port_name, settings, 1)) {
            error = "端口 " + port_->port_label + ": " + client_.get_error();
            return false;
        }
    }

    if (port_->timeout_ms > 0 && !client_.set_response_timeout(port_->timeout_ms)) {
        error = "端口 " + port_->port_label + ": " + client_.get_error();
        client_.close();
        return false;
    }
    return true;
}

void AcquisitionEngine::run() {
    const int interval_ms = port_->poll_interval_ms > 0 ? port_->poll_interval_ms : 1000;
    const auto interval = std::chrono::milliseconds(interval_ms);
    auto next = std::chrono::steady_clock::now();

    while (!stop_requested_) {
        // 连续失败后的重连：先关旧连接（触发时已关），再按退避间隔重开
        if (reopen_pending_ && now_ms() >= next_open_ms_) {
            client_.close();
            std::string error;
            if (open_client(error)) {
                reopen_pending_ = false;
                fail_streak_ = 0;
                reopen_interval_ms_ = kReconnectMinMs;
                for (auto& channel : plan_) {
                    for (auto& block : channel.blocks) {
                        block.fail_count = 0;
                        block.next_try_ms = 0;
                    }
                }
                if (link_down_) {
                    std::cout << "[采集] 端口 " << port_->port_label << " 连接已恢复\n";
                    link_down_ = false;
                }
            } else {
                next_open_ms_ = now_ms() + reopen_interval_ms_;
                reopen_interval_ms_ = kReconnectMaxMs;
            }
        }

        poll_once();

        next += interval;
        const auto now = std::chrono::steady_clock::now();
        // 落后不追赶：保证两轮之间至少间隔一个周期，避免连续轮询占满总线
        if (next < now) next = now + interval;

        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait_until(lock, next, [this] { return stop_requested_.load(); });
    }
    running_ = false;
}

void AcquisitionEngine::poll_once() {
    std::fill(frame_.points.begin(), frame_.points.end(), PointValue{});
    frame_.seq = ++seq_;

    std::vector<uint16_t> words;
    int ok_blocks = 0;
    int tried_blocks = 0;   // 退避跳过的不算尝试
    const int64_t now = now_ms();

    for (auto& channel : plan_) {
        if (!client_.set_slave_id(channel.slave_id)) {
            for (const auto& block : channel.blocks) {
                for (const auto& group : block.regs) {
                    for (uint32_t id : group.tag_ids) {
                        frame_.points[id].quality = Quality::Timeout;
                    }
                }
            }
            continue;
        }

        for (auto& block : channel.blocks) {
            const int count = block.block->length;
            if (count <= 0) continue;

            // 退避期内跳过读取（点位照常上报 Timeout，不占用总线）
            if (block.next_try_ms > now) {
                for (const auto& group : block.regs) {
                    for (uint32_t id : group.tag_ids) {
                        frame_.points[id].quality = Quality::Timeout;
                    }
                }
                continue;
            }

            words.resize(static_cast<std::size_t>(count));
            ++tried_blocks;
            if (!client_.read_holding_registers(block.block->start_addr, count, words.data())) {
                ++block.fail_count;
                const std::size_t idx = std::min<std::size_t>(
                    static_cast<std::size_t>(block.fail_count - 1),
                    kBlockBackoffSteps - 1);
                block.next_try_ms = now + kBlockBackoffMs[idx];
                if (block.fail_count == 1 || block.fail_count % 10 == 0) {
                    std::cout << "[采集] 端口 " << port_->port_label << " 从站 "
                              << channel.slave_id << " block@" << block.block->start_addr
                              << " 读取失败(第 " << block.fail_count << " 次): "
                              << client_.get_error() << "\n";
                }
                for (const auto& group : block.regs) {
                    for (uint32_t id : group.tag_ids) {
                        frame_.points[id].quality = Quality::Timeout;
                    }
                }
                continue;
            }
            ++ok_blocks;
            block.fail_count = 0;
            block.next_try_ms = 0;

            for (const auto& group : block.regs) {
                const uint16_t* regs = words.data() + group.word_offset;
                for (uint32_t id : group.tag_ids) {
                    const TagDef& tag = tags_->table.tags[id];
                    decode_register(*group.reg, tag.bit_index, regs, frame_.points[id]);
                }
            }
        }
    }

    // 本轮尝试过读取但全部失败（串口拔插 / TCP 断开等）累计到阈值后关闭连接等待重连；
    // 任一成功即视为链路正常（部分从站掉线重开无益），全部处于退避期则计数保持
    if (ok_blocks > 0) {
        fail_streak_ = 0;
    } else if (tried_blocks > 0) {
        if (++fail_streak_ >= kReconnectAfterFailures && !reopen_pending_) {
            reopen_pending_ = true;
            next_open_ms_ = now_ms() + kReconnectMinMs;
            client_.close();
            if (!link_down_) {
                std::cout << "[采集] 端口 " << port_->port_label << " 连续 " << fail_streak_
                          << " 轮读取失败，关闭连接，" << kReconnectMinMs / 1000
                          << "s 后重连\n";
                link_down_ = true;
            }
        }
    }

    frame_.ts_ms = now_ms();
    // 本引擎负责的点位统一打时间戳（含解码失败 Bad），SnapshotStore 据此判断本帧覆盖面
    for (const auto& channel : plan_) {
        for (const auto& block : channel.blocks) {
            for (const auto& group : block.regs) {
                for (uint32_t id : group.tag_ids) {
                    frame_.points[id].ts_ms = frame_.ts_ms;
                }
            }
        }
    }

    if (callback_) 
        callback_(frame_);
}
