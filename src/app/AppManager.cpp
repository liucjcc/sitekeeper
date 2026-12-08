#include "app/AppManager.h"

#include <chrono>
#include <iomanip>
#include <iostream>
#include <sstream>

#include "snap/ComputedEvaluator.h"

namespace {

	const char* transform_name(TransformType type) {
		switch (type) {
		case TransformType::None: return "none";
		case TransformType::Formula: return "formula";
		case TransformType::BCD: return "bcd";
		}
		return "?";
	}

	std::string tag_display_name(const TagDef& tag) {
		const RegisterConfig& reg = *tag.reg;
		if (tag.bit_index >= 0) {
			for (const auto& bit : reg.bits) {
				if (bit.bit == tag.bit_index) {
					return display_name(reg) + "." + display_name(bit);
				}
			}
			return display_name(reg) + "#" + std::to_string(static_cast<int>(tag.bit_index));
		}
		return display_name(reg);
	}

	std::string tag_name(const TagDef& tag) {
		const RegisterConfig& reg = *tag.reg;
		if (tag.bit_index >= 0) {
			for (const auto& bit : reg.bits) {
				if (bit.bit == tag.bit_index && !bit.name.empty()) {
					return reg.name + "." + bit.name;
				}
			}
			return reg.name + "#" + std::to_string(static_cast<int>(tag.bit_index));
		}
		return reg.name;
	}

	std::string port_text(const ModbusConfig& cfg, const TagDef& tag) {
		const PortConfig* port = find_port(cfg, tag);
		if (!port) return "-";
		return port->port_label.empty() ? port->port_name : port->port_label;
	}

	std::string channel_text(const ModbusConfig& cfg, const TagDef& tag) {
		const ChannelConfig* ch = cfg.find_channel(tag.channel_id);
		return ch ? ch->name : "-";
	}

	std::string slave_id_text(const ModbusConfig& cfg, const TagDef& tag) {
		const ChannelConfig* ch = cfg.find_channel(tag.channel_id);
		return ch ? std::to_string(ch->slave_id) : "-";
	}

	void print_control_masks(const ControlLoop& control) {
		std::cout << "  位图: DI=0x" << std::hex << control.di_mask()
			<< " DO=0x" << control.do_mask() << std::dec << "\n";
	}
}

AppManager::~AppManager() {
	stop();
}

bool AppManager::start(const std::string& config_path, const std::string& app_config_path,
	std::string& error) {
	error.clear();
	if (!engines_.empty()) {
		error = "AppManager 已在运行";
		return false;
	}

	if (!modbus_config_.load_config(config_path, error)) return false;
	if (!app_config_.load_config(app_config_path, error)) return false;
	if (!compile_tags(modbus_config_, compiled_, error)) return false;
	config_path_ = config_path;

	std::cout << "配置: " << config_path << "\n"
		<< "端口: " << modbus_config_.ports().size()
		<< "  点位: " << compiled_.table.tags.size()
		<< "  计算点: " << compiled_.computed.size() << "\n";
	print_compiled_tags();

	for (const auto& port : modbus_config_.ports()) {
		if (!port.enable) {
			std::cout << "端口 " << port.port_label << " 已停用，跳过\n";
			continue;
		}

		std::string err;
		std::unique_ptr<AcquisitionEngine> engine(new AcquisitionEngine());
		const bool ok = engine->start(
			port, compiled_,
			[this](const AcquisitionFrame& frame) {
				snap_.apply(frame);
				evaluate_computed(compiled_, snap_);
			},
			err);
		if (!ok) {
			std::cout << "端口 " << port.port_label << " 启动失败: " << err << "\n";
			continue;
		}
		engines_.push_back(std::move(engine));
	}

	if (engines_.empty()) {
		error = "没有可运行的采集端口";
		return false;
	}

	{
		std::string state_dir;
		const std::size_t slash = config_path.find_last_of("/\\");
		if (slash != std::string::npos) state_dir = config_path.substr(0, slash + 1);
		control_.set_state_path(state_dir + "do_state.json");
	}

	if (modbus_config_.has_control()) {
		std::string ctl_err;
		if (control_.start(modbus_config_.control(), ctl_err)) {
			control_stop_ = false;
			control_thread_ = std::thread(&AppManager::control_thread, this,
				modbus_config_.control().di_poll_interval_ms);
			std::cout << "控制回路已启动: " << modbus_config_.control().port_label
				<< " (" << modbus_config_.control().port_name << ")\n";
		}
		else {
			std::cout << "控制回路启动失败: " << ctl_err << "\n";
		}
	}

	AlarmService::Executor executor;
	AlarmService::DOStateRead read_do;
	AlarmService::ManualCheck manual_check;
	if (control_.running()) {
		executor = [this](const ControlRequest& request) {
			return control_.execute(request);
		};
		read_do = [this](uint8_t do_no) { return control_.logical_do(do_no); };
		manual_check = [this](uint8_t do_no) {
			return control_.manual_override_until(do_no) > 0;
		};
	}

	std::string alarm_err;
	const bool alarm_ok = alarm_.start(modbus_config_, compiled_,
		[this] { return snap_.all(); },
		[this](const AlarmState& state) {
			std::ostringstream line;
			line << "[告警] ";
			if (state.level == AlarmLevel::High) line << "高 ";
			else if (state.level == AlarmLevel::Low) line << "低 ";
			else line << "恢复 ";
			const std::vector<AlarmRuleConfig>& rules = modbus_config_.alarm_rules();
			if (state.rule_index < rules.size()) {
				line << rules[state.rule_index].code << " "
					<< display_name(rules[state.rule_index]) << " ";
			}
			line << point_label(compiled_, state.tag_id)
				<< " = " << state.value << "\n";
			std::cout << line.str();
			api_.push_alarm(state);          // SSE event: alarm（api 未启动时进队列暂存）
		},
		executor, read_do, manual_check, alarm_err);
	if (!alarm_ok) {
		error = alarm_err;
		return false;
	}

	if (app_config_.has_console()) {
		std::string console_err;
		ConsoleServer::OverrideClear override_clear;
		if (control_.running()) {
			override_clear = [this](uint8_t do_no) {
				control_.clear_manual_override(do_no);
			};
		}
		if (!console_.start(app_config_.console().port, compiled_, modbus_config_, config_path_,
			[this] { return snap_.all(); }, executor, override_clear, console_err)) {
			std::cout << "console 启动失败: " << console_err << "\n";
		}
	}

	if (app_config_.has_api()) {
		std::string api_err;
		const ControlLoop* api_control = control_.running() ? &control_ : nullptr;
		if (!api_.start(app_config_.api(), compiled_, modbus_config_,
			[this] { return snap_.all(); }, executor, api_control, config_path_, api_err)) {
			std::cout << "api 启动失败: " << api_err << "\n";
		}
	}
	return true;
}

void AppManager::stop() {
	api_.stop();
	console_.stop();
	alarm_.stop();
	{
		std::lock_guard<std::mutex> lock(control_mtx_);
		control_stop_ = true;
	}
	control_cv_.notify_all();
	if (control_thread_.joinable()) control_thread_.join();
	control_.stop();

	for (auto& engine : engines_) engine->stop();
	engines_.clear();
}

void AppManager::control_thread(int interval_ms) {
	const auto interval = std::chrono::milliseconds(interval_ms > 0 ? interval_ms : 1000);
	std::unique_lock<std::mutex> lock(control_mtx_);
	while (!control_stop_) {
		if (control_cv_.wait_for(lock, interval, [this] { return control_stop_.load(); })) {
			break;
		}
		lock.unlock();
		control_.poll_di();
		control_.poll_do();
		lock.lock();
	}
}

const char* quality_name(Quality quality) {
	switch (quality) {
	case Quality::Good: return "Good";
	case Quality::Timeout: return "Timeout";
	case Quality::Bad: return "Bad";
	}
	return "?";
}

void AppManager::print_compiled_tags() const {
	const std::vector<TagDef>& tags = compiled_.table.tags;
	std::cout << "点表: " << compiled_.by_channel.size() << " 通道, " << tags.size() << " 个数据点\n"
		;
	for (const auto& entry : compiled_.by_channel) {
		const int channel_id = entry.first;
		const ChannelConfig* channel = modbus_config_.find_channel(channel_id);
		std::cout << "  通道 ch=" << channel_id;
		if (channel != nullptr) std::cout << " " << display_name(*channel);
		std::cout << " (" << entry.second.size() << " 个点)\n";

		for (uint32_t id : entry.second) {
			const TagDef& tag = tags[id];
			const RegisterConfig& reg = *tag.reg;
			std::cout << "    tag " << tag.id << " addr=" << tag.reg_addr;
			if (tag.bit_index >= 0) {
				std::cout << " bit=" << static_cast<int>(tag.bit_index);
			}
			std::cout << " " << tag_display_name(tag)
				<< " <" << value_type_to_string(reg.type);
			if (reg.type == RegValueType::Int32 || reg.type == RegValueType::Uint32 ||
				reg.type == RegValueType::Float) {
				std::cout << " " << byte_order_to_string(reg.byte_order);
			}
			std::cout << ">";
			if (reg.decimals != 0) std::cout << " dec=" << reg.decimals;
			if (!reg.unit.empty()) std::cout << " unit=" << reg.unit;
			if (reg.transform.type != TransformType::None) {
				std::cout << " transform=" << transform_name(reg.transform.type);
				if (reg.transform.type == TransformType::Formula) {
					std::cout << "(" << reg.transform.expression << ")";
				}
				else if (reg.transform.type == TransformType::BCD) {
					std::cout << "(" << reg.transform.bcd_digits << ")";
				}
			}
			std::cout << "\n";
		}
	}
	if (!compiled_.computed.empty()) {
		std::cout << "  计算点: " << compiled_.computed.size() << " 个\n";
		for (const auto& def : compiled_.computed) {
			const FormulaConfig& formula = *def.formula;
			std::cout << "    tag " << def.id << " " << display_name(formula)
				<< " <" << formula.expression << ">";
			if (formula.decimals != 0) std::cout << " dec=" << formula.decimals;
			if (!formula.unit.empty()) std::cout << " unit=" << formula.unit;
			std::cout << " inputs:";
			for (std::size_t i = 0; i < formula.inputs.size(); ++i) {
				std::cout << " " << formula.inputs[i].first << "=tag" << def.input_ids[i]
					<< "(" << formula.inputs[i].second << ")";
			}
			std::cout << "\n";
		}
	}
}

void AppManager::print_snapshot() {
	const std::vector<PointValue> values = snap_.all();
	if (values.size() < compiled_.table.tags.size()) {
		std::cout << "== 快照: 暂无数据 ==\n";
		return;
	}

	const std::ios::fmtflags old_flags = std::cout.flags();
	const std::streamsize old_precision = std::cout.precision();

	std::cout << "== 快照 seq=" << snap_.seq()
		<< " ts=" << snap_.ts_ms() << " ==\n";
	std::cout << std::right
		<< "  " << std::setw(4) << "id"
		<< " " << std::setw(14) << "value"
		<< " " << std::setw(14) << "raw"
		<< " " << std::left << std::setw(10) << "quality"
		<< " " << std::setw(12) << "port_label"
		<< " " << std::right << std::setw(9) << "slave_id"
		<< " " << std::left << std::setw(16) << "channel_name"
		<< " " << std::right << std::setw(7) << "address"
		<< " " << std::left << std::setw(24) << "name"
		<< " label\n";
	std::cout << std::fixed << std::setprecision(5);
	for (const auto& tag : compiled_.table.tags) {
		const PointValue& point = values[tag.id];
		std::cout << std::right
			<< "  " << std::setw(4) << tag.id
			<< " " << std::setw(14) << point.value
			<< " " << std::setw(14) << point.raw
			<< " " << std::left << std::setw(10) << quality_name(point.quality)
			<< " " << std::setw(12) << port_text(modbus_config_, tag)
			<< " " << std::right << std::setw(9) << slave_id_text(modbus_config_, tag)
			<< " " << std::left << std::setw(16) << channel_text(modbus_config_, tag)
			<< " " << std::right << std::setw(7) << tag.reg_addr
			<< " " << std::left << std::setw(24) << tag_name(tag)
			<< " " << tag_display_name(tag) << "\n";
	}
	for (const auto& def : compiled_.computed) {
		if (def.id >= values.size()) break;
		const FormulaConfig& formula = *def.formula;
		const PointValue& point = values[def.id];
		std::cout << std::right
			<< "  " << std::setw(4) << def.id
			<< " " << std::setw(14) << point.value
			<< " " << std::setw(14) << point.raw
			<< " " << std::left << std::setw(10) << quality_name(point.quality)
			<< " " << std::setw(12) << "-"
			<< " " << std::right << std::setw(9) << "-"
			<< " " << std::left << std::setw(16) << "computed"
			<< " " << std::right << std::setw(7) << "-"
			<< " " << std::left << std::setw(24) << formula.name
			<< " " << display_name(formula) << "\n";
	}

	std::cout.flags(old_flags);
	std::cout.precision(old_precision);
}

void AppManager::print_control() {
	if (!control_.running()) return;
	std::cout << "\n----------------------control-----------------------\n";
	print_control_masks(control_);
	std::cout << "  DI:";
	for (int i = 0; i < ControlLoop::kIoCount; ++i) {
		const ControlIoValue value = control_.di(static_cast<uint8_t>(i));
		std::cout << " " << i << "=" << (value.value ? 1 : 0);
		if (value.quality != Quality::Good) {
			std::cout << "(" << quality_name(value.quality) << ")";
		}
	}
	std::cout << "\n  DO:";
	for (int i = 0; i < ControlLoop::kIoCount; ++i) {
		const ControlIoValue value = control_.logical_do(static_cast<uint8_t>(i));
		std::cout << " " << i << "=" << (value.value ? 1 : 0);
		if (value.quality != Quality::Good) {
			std::cout << "(" << quality_name(value.quality) << ")";
		}
	}
	std::cout << "\n";
}
