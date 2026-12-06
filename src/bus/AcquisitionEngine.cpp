#include "bus/AcquisitionEngine.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>

#include "bus/Decode.h"

namespace {

int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

bool split_host_port(const std::string& text, std::string& host, int& port) {
    const std::size_t pos = text.rfind(':');
    if (pos == std::string::npos || pos == 0 || pos + 1 >= text.size()) return false;
    host = text.substr(0, pos);
    port = std::atoi(text.c_str() + pos + 1);
    return port > 0 && port <= 65535;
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
    stop_requested_ = false;
    running_ = true;
    thread_ = std::thread(&AcquisitionEngine::run, this);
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
        return true;
    }

    SerialSettings settings;
    if (!ModbusClient::parse_serial_settings(port_->port_settings, settings)) {
        error = "端口 " + port_->port_label + ": " + settings.error;
        return false;
    }
    if (!client_.open_rtu(port_->port_name, settings, 1)) {
        error = "端口 " + port_->port_label + ": " + client_.get_error();
        return false;
    }
    return true;
}

void AcquisitionEngine::run() {
    const int interval_ms = port_->poll_interval_ms > 0 ? port_->poll_interval_ms : 1000;
    const auto interval = std::chrono::milliseconds(interval_ms);
    auto next = std::chrono::steady_clock::now();

    while (!stop_requested_) {
        poll_once();

        next += interval;
        const auto now = std::chrono::steady_clock::now();
        if (next < now) next = now;   // 落后时不追赶

        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait_until(lock, next, [this] { return stop_requested_.load(); });
    }
    running_ = false;
}

void AcquisitionEngine::poll_once() {
    std::fill(frame_.points.begin(), frame_.points.end(), PointValue{});
    frame_.seq = ++seq_;

    std::vector<uint16_t> words;

    for (const auto& channel : plan_) {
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

        for (const auto& block : channel.blocks) {
            const int count = block.block->length;
            if (count <= 0) continue;

            words.resize(static_cast<std::size_t>(count));
            if (!client_.read_holding_registers(block.block->start_addr, count, words.data())) {
                for (const auto& group : block.regs) {
                    for (uint32_t id : group.tag_ids) {
                        frame_.points[id].quality = Quality::Timeout;
                    }
                }
                continue;
            }

            for (const auto& group : block.regs) {
                const uint16_t* regs = words.data() + group.word_offset;
                for (uint32_t id : group.tag_ids) {
                    const TagDef& tag = tags_->table.tags[id];
                    decode_register(*group.reg, tag.bit_index, regs, frame_.points[id]);
                }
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
