#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <modbus.h>
#include <nlohmann/json.hpp>

#include "alarm/AlarmEvaluator.h"
#include "alarm/LinkageController.h"
#include "api/ApiServer.h"
#include "bus/Decode.h"
#include "bus/Formula.h"
#include "control/ControlLoop.h"
#include "cpp-httplib/httplib.h"
#include "snap/ComputedEvaluator.h"
#include "snap/SnapshotStore.h"
#include "tag/TagCompiler.h"

namespace {

void require(bool condition, const std::string& message) {
	if (!condition) throw std::runtime_error(message);
}

void require_close(double actual, double expected, double epsilon, const std::string& message) {
	require(std::fabs(actual - expected) <= epsilon,
			message + ": actual=" + std::to_string(actual) +
			", expected=" + std::to_string(expected));
}

std::string write_temp_config(const std::string& content) {
	const std::string path = "sitekeeper_test_config.json";
	std::ofstream out(path.c_str(), std::ios::trunc);
	require(out.is_open(), "无法创建临时配置文件");
	out << content;
	out.close();
	return path;
}

void test_json_config_and_tag_compiler() {
	const std::string path = write_temp_config(R"json({
		"byte_order_presets": {"default": "CDAB"},
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 100,
					"length": 3,
					"registers": [
						{"name": "voltage", "type": "float", "offset": 0},
						{"name": "status", "type": "uint16", "offset": 2,
						 "bits": [{"bit": 0, "name": "ready"}, {"bit": 3, "name": "alarm"}]}
					]
				}]
			}]
		}],
		"control": {
			"port_label": "ctl",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"slave_id": 1,
			"do_channels": [{"do_no": 2, "name": "fan"}]
		},
		"alarm": [
			{"code": 1001, "name": "voltage_high", "tag": "voltage",
			 "condition": {"type": "limit", "max": 250},
			 "delay": 30,
			 "linkage": {"do_no": 2, "target": 1, "restore": 0}},
			{"code": 2001, "name": "ready_off", "tag": "status.ready",
			 "condition": {"type": "status", "value": 0}}
		]
	})json");

	ModbusConfig config;
	std::string error;
	require(config.load_config(path, error), "合法 JSON 配置加载失败: " + error);
	require(config.ports().size() == 1, "端口数量错误");
	require(config.ports()[0].channels[0].slave_id == 1, "从站地址解析错误");
	require(config.ports()[0].channels[0].blocks[0].registers[0].byte_order == ByteOrder32::CDAB,
			"32 位默认字节序继承错误");
	require(config.alarm_rules().size() == 2, "报警规则数量错误");
	require(config.alarm_rules()[0].condition.has_max &&
			config.alarm_rules()[0].condition.max_value == 250.0, "阈值规则解析错误");
	require(config.alarm_rules()[1].condition.type == AlarmCondition::Type::Status &&
			config.alarm_rules()[1].condition.value == 0, "位状态规则解析错误");
	require(config.alarm_rules()[1].tag == "status.ready", "规则 tag 解析错误");
	require(config.alarm_rules()[0].code == 1001 && config.alarm_rules()[1].code == 2001,
			"规则 code 解析错误");
	require(config.alarm_rules()[0].delay == 30 && config.alarm_rules()[1].delay == 5,
			"规则 delay 解析/默认值错误");
	require(config.alarm_rules()[0].has_linkage &&
			config.alarm_rules()[0].linkage.target &&
			!config.alarm_rules()[0].linkage.restore, "联动 0/1 布尔解析错误");

	CompiledTags compiled;
	require(compile_tags(config, compiled, error), "点表编译失败: " + error);
	require(compiled.table.tags.size() == 3, "点表数量错误");
	require(compiled.by_channel[1].size() == 3, "按通道点表索引错误");
	require(compiled.table.tags[1].bit_index == 0, "bit 点位展开错误");
	require(compiled.table.tags[2].bit_index == 3, "第二个 bit 点位展开错误");

	std::remove(path.c_str());

	const std::string invalid_path = write_temp_config("{\"ports\":[{\"port_label\":\"bad\"}]}");
	ModbusConfig invalid;
	require(!invalid.load_config(invalid_path, error), "缺失 channels 的配置未被拒绝");
	require(!error.empty(), "配置错误信息为空");
	std::remove(invalid_path.c_str());

	const std::string bad_rule_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "a", "type": "uint16", "offset": 0}]
				}]
			}]
		}],
		"alarm": [{"name": "x", "tag": "a",
		           "condition": {"type": "limit", "max": 1, "min": 0}}]
	})json");
	ModbusConfig bad_rule;
	require(!bad_rule.load_config(bad_rule_path, error), "max 与 min 同写未被拒绝");
	std::remove(bad_rule_path.c_str());

	const std::string no_code_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "a", "type": "uint16", "offset": 0}]
				}]
			}]
		}],
		"alarm": [{"name": "x", "tag": "a", "condition": {"type": "limit", "max": 1}}]
	})json");
	ModbusConfig no_code;
	require(!no_code.load_config(no_code_path, error), "启用规则缺少 code 未被拒绝");
	std::remove(no_code_path.c_str());

	const std::string dup_code_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "a", "type": "uint16", "offset": 0}]
				}]
			}]
		}],
		"alarm": [
			{"code": 1001, "name": "x", "tag": "a", "condition": {"type": "limit", "max": 1}},
			{"code": 1001, "name": "y", "tag": "a", "condition": {"type": "limit", "min": 0}}
		]
	})json");
	ModbusConfig dup_code;
	require(!dup_code.load_config(dup_code_path, error), "规则 code 重复未被拒绝");
	std::remove(dup_code_path.c_str());
}

void test_byte_order_and_quality() {
	require(combine32(0x1122, 0x3344, ByteOrder32::ABCD) == 0x11223344u, "ABCD 解码错误");
	require(combine32(0x1122, 0x3344, ByteOrder32::BADC) == 0x22114433u, "BADC 解码错误");
	require(combine32(0x1122, 0x3344, ByteOrder32::CDAB) == 0x33441122u, "CDAB 解码错误");
	require(combine32(0x1122, 0x3344, ByteOrder32::DCBA) == 0x44332211u, "DCBA 解码错误");

	RegisterConfig reg;
	reg.type = RegValueType::Uint32;
	reg.length = 2;
	reg.byte_order = ByteOrder32::ABCD;
	uint16_t words[] = {0x0001, 0x0002};
	PointValue point;
	decode_register(reg, -1, words, point);
	require(point.quality == Quality::Good, "uint32 质量错误");
	require(point.raw == 65538.0 && point.value == 65538.0, "uint32 数值错误");

	reg.type = RegValueType::Uint16;
	reg.length = 1;
	words[0] = 0x0008;
	decode_register(reg, 3, words, point);
	require(point.quality == Quality::Good && point.value == 1.0, "bit 解码错误");

	reg.type = RegValueType::Uint16;
	reg.transform.type = TransformType::BCD;
	reg.transform.bcd_digits = 4;
	words[0] = 0x1234;
	decode_register(reg, -1, words, point);
	require(point.quality == Quality::Good && point.value == 1234.0, "BCD 解码错误");
	words[0] = 0x1A34;
	decode_register(reg, -1, words, point);
	require(point.quality == Quality::Bad, "非法 BCD 未标记 Bad");

	reg.transform.type = TransformType::None;
	reg.type = RegValueType::Float;
	reg.length = 2;
	reg.byte_order = ByteOrder32::ABCD;
	words[0] = 0x7FC0;
	words[1] = 0x0000;
	decode_register(reg, -1, words, point);
	require(point.quality == Quality::Bad, "NaN 未标记 Bad");
}

void test_alarm_rules_trigger_restore_and_freeze() {
	const std::string path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 2,
					"registers": [
						{"name": "a", "type": "uint16", "offset": 0},
						{"name": "b", "type": "uint16", "offset": 1,
						 "bits": [{"bit": 0, "name": "ok"}]}
					]
				}]
			}]
		}],
		"alarm": [
			{"code": 1001, "name": "a_high", "tag": "a", "delay": 0, "condition": {"type": "limit", "max": 20}},
			{"code": 1002, "name": "a_low", "tag": "a", "delay": 0, "condition": {"type": "limit", "min": 10}},
			{"code": 2001, "name": "ok_off", "tag": "b.ok", "delay": 0, "condition": {"type": "status", "value": 0}}
		]
	})json");

	ModbusConfig config;
	std::string error;
	require(config.load_config(path, error), "报警规则配置加载失败: " + error);
	CompiledTags compiled;
	require(compile_tags(config, compiled, error), "报警规则点表编译失败: " + error);

	AlarmEvaluator evaluator;
	require(evaluator.start(config, compiled, error), "报警评估器启动失败: " + error);
	std::vector<AlarmState> events;
	evaluator.set_callback([&events](const AlarmState& state) { events.push_back(state); });

	std::vector<PointValue> values(2);
	values[0].quality = Quality::Good;
	values[0].value = 25.0;
	values[0].ts_ms = 1;
	values[1].quality = Quality::Good;
	values[1].value = 1.0;
	values[1].ts_ms = 1;
	evaluator.evaluate(values);
	require(events.size() == 1, "高阈值告警事件数量错误");
	require(events[0].rule_index == 0 && events[0].tag_id == 0 &&
			events[0].level == AlarmLevel::High, "高阈值告警规则映射错误");

	evaluator.evaluate(values);
	require(events.size() == 1, "相同告警被重复上报");

	values[0].quality = Quality::Timeout;
	values[0].value = 0.0;
	evaluator.evaluate(values);
	require(events.size() == 1 && evaluator.active().size() == 1, "坏点未冻结告警");

	values[0].quality = Quality::Good;
	values[0].value = 15.0;
	values[0].ts_ms = 2;
	evaluator.evaluate(values);
	require(events.size() == 2 && events[1].rule_index == 0 &&
			events[1].level == AlarmLevel::None, "高阈值告警恢复未触发");
	require(evaluator.active().empty(), "恢复后仍有活动告警");

	values[0].value = 5.0;
	values[0].ts_ms = 3;
	evaluator.evaluate(values);
	require(events.size() == 3 && events[2].rule_index == 1 &&
			events[2].level == AlarmLevel::Low, "低阈值告警未触发");

	values[1].value = 0.0;
	values[1].ts_ms = 3;
	evaluator.evaluate(values);
	require(events.size() == 4 && events[3].rule_index == 2 &&
			events[3].level == AlarmLevel::Low, "位状态告警未触发");
	require(evaluator.active().size() == 2, "活动告警数量错误");

	std::remove(path.c_str());

	// status 条件引用整寄存器 → 评估器启动失败
	const std::string bad_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "a", "type": "uint16", "offset": 0}]
				}]
			}]
		}],
		"alarm": [{"code": 2001, "name": "bad", "tag": "a", "condition": {"type": "status", "value": 1}}]
	})json");
	ModbusConfig bad_config;
	require(bad_config.load_config(bad_path, error), "坏报警规则配置加载阶段不应失败");
	CompiledTags bad_compiled;
	require(compile_tags(bad_config, bad_compiled, error), "坏报警规则点表编译不应失败");
	AlarmEvaluator bad_evaluator;
	require(!bad_evaluator.start(bad_config, bad_compiled, error),
			"status 引用整寄存器未被拒绝");
	require(!error.empty(), "报警规则错误信息为空");
	std::remove(bad_path.c_str());
}

void test_alarm_delay_confirm() {
	const std::string path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "a", "type": "uint16", "offset": 0}]
				}]
			}]
		}],
		"alarm": [{"code": 3001, "name": "a_high_delay", "tag": "a", "delay": 1,
		           "condition": {"type": "limit", "max": 10}}]
	})json");
	ModbusConfig config;
	std::string error;
	require(config.load_config(path, error), "延时确认配置加载失败: " + error);
	CompiledTags compiled;
	require(compile_tags(config, compiled, error), "延时确认点表编译失败: " + error);

	AlarmEvaluator evaluator;
	require(evaluator.start(config, compiled, error), "延时确认评估器启动失败: " + error);
	std::vector<AlarmState> events;
	evaluator.set_callback([&events](const AlarmState& state) { events.push_back(state); });

	std::vector<PointValue> values(1);
	values[0].quality = Quality::Good;
	values[0].value = 25.0;
	values[0].ts_ms = 1;
	evaluator.evaluate(values);
	require(events.empty(), "延时未到即触发告警");

	std::this_thread::sleep_for(std::chrono::milliseconds(1100));
	evaluator.evaluate(values);
	require(events.size() == 1 && events[0].level == AlarmLevel::High,
			"延时到期未触发告警");

	values[0].value = 5.0;
	values[0].ts_ms = 2;
	evaluator.evaluate(values);
	require(events.size() == 2 && events[1].level == AlarmLevel::None,
			"延时规则恢复未立即触发");
	std::remove(path.c_str());
}

void test_formula_transform() {
	require_close(eval_formula("x*10", 2.5), 25.0, 1e-9, "公式乘法错误");
	require_close(eval_formula("x*2+1", 3.0), 7.0, 1e-9, "公式混合运算错误");
	require_close(eval_formula("x*/2", 5.0), 5.0, 1e-9, "非法公式应保留原值");

	RegisterConfig reg;
	reg.type = RegValueType::Uint16;
	reg.length = 1;
	reg.transform.type = TransformType::Formula;
	reg.transform.expression = "x*0.1";
	uint16_t words[] = {1234};
	PointValue point;
	decode_register(reg, -1, words, point);
	require(point.quality == Quality::Good, "公式变换质量错误");
	require_close(point.raw, 1234.0, 1e-9, "公式变换 raw 错误");
	require_close(point.value, 123.4, 1e-9, "公式变换 value 错误");
}

void test_computed_formula() {
	std::vector<FormulaVar> vars;
	vars.push_back(FormulaVar{"x1", 2.0});
	vars.push_back(FormulaVar{"x2", 3.0});
	double result = 0.0;
	require(eval_formula("x1+x2", vars, result), "多变量公式求值失败");
	require_close(result, 5.0, 1e-9, "多变量公式结果错误");
	require(!eval_formula("x1+x3", vars, result), "引用未定义变量应求值失败");

	const std::string path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 2,
					"registers": [
						{"name": "a", "type": "uint16", "offset": 0},
						{"name": "b", "type": "uint16", "offset": 1,
						 "bits": [{"bit": 0, "name": "ok"}]}
					]
				}]
			}]
		}],
		"formulas": [{
			"name": "sum_ab",
			"label": "求和",
			"expression": "x1+x2*10",
			"unit": "kPa",
			"decimals": 2,
			"inputs": {"x1": "a", "x2": "b.ok"}
		}]
	})json");

	ModbusConfig config;
	std::string error;
	require(config.load_config(path, error), "含公式配置加载失败: " + error);
	require(config.formulas().size() == 1, "公式数量错误");

	CompiledTags compiled;
	require(compile_tags(config, compiled, error), "含公式点表编译失败: " + error);
	require(compiled.table.tags.size() == 2, "采集点表数量错误");
	require(compiled.computed.size() == 1, "计算点数量错误");
	require(compiled.total_points() == 3, "总点位数错误");
	require(compiled.computed[0].id == 2, "计算点 id 未顺延");
	require(compiled.computed[0].input_ids.size() == 2, "计算点输入数量错误");
	require(compiled.computed[0].input_ids[0] == 0, "输入 1 解析错误");
	require(compiled.computed[0].input_ids[1] == 1, "输入 2 解析错误");

	SnapshotStore snap;
	AcquisitionFrame frame;
	frame.seq = 1;
	frame.ts_ms = 1000;
	frame.points.resize(2);
	frame.points[0].value = 2.0;
	frame.points[0].raw = 2.0;
	frame.points[0].ts_ms = 1000;
	frame.points[0].quality = Quality::Good;
	frame.points[1].value = 1.0;
	frame.points[1].raw = 1.0;
	frame.points[1].ts_ms = 1000;
	frame.points[1].quality = Quality::Good;
	snap.apply(frame);

	evaluate_computed(compiled, snap);
	PointValue out = snap.get(2);
	require(out.quality == Quality::Good, "计算点质量错误");
	require_close(out.value, 12.0, 1e-9, "计算点结果错误");

	frame.seq = 2;
	frame.points[1].quality = Quality::Bad;
	snap.apply(frame);
	evaluate_computed(compiled, snap);
	out = snap.get(2);
	require(out.quality == Quality::Bad, "坏输入时计算点未标 Bad");
	require_close(out.value, 0.0, 1e-9, "坏输入时计算点值未清零");

	std::remove(path.c_str());

	const std::string bad_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "a", "type": "uint16", "offset": 0}]
				}]
			}]
		}],
		"formulas": [{"name": "f", "expression": "x1", "inputs": {"x1": "missing"}}]
	})json");
	ModbusConfig bad_config;
	require(bad_config.load_config(bad_path, error), "缺失输入的配置加载阶段不应失败");
	CompiledTags bad_compiled;
	require(!compile_tags(bad_config, bad_compiled, error), "未知输入点位未被拒绝");
	std::remove(bad_path.c_str());
}

void test_control_not_running_and_connection_failure() {
	ControlLoop loop;
	ControlRequest request;
	request.cmd_id = 7;
	request.do_no = 0;
	ControlResult result = loop.execute(request);
	require(!result.ok && result.cmd_id == 7 && result.err_code == ControlError::NotRunning,
			"未运行控制请求结果错误");

	ControlConfig config;
	config.slave_id = 1;
	config.port_name = "127.0.0.1:16547";
	config.port_settings = "tcp";
	std::string error;
	require(!loop.start(config, error), "不存在的 Modbus TCP 服务错误启动");
	require(!error.empty(), "连接失败错误信息为空");
}

class ModbusTestServer {
public:
	enum class DiMode {
		Static,          // 始终使用 dis 预设值（默认全 0）
		FollowDo,        // 每次回复后 DI 跟随 DO
		FollowInverted,  // 每次回复后 DI 取 DO 的反
		FollowAfter,     // 前 follow_after 次回复后开始跟随 DO
		CloseAfterDoRead,// 回复 FC01（写后回读）后关闭连接（模拟其后 DI 读失败）
		DoReadLag        // FC01 回读前 follow_after 次返回写前快照（<0 = 始终滞后）
	};

	explicit ModbusTestServer(int port, const std::vector<uint8_t>& coils = {},
	                          DiMode di_mode = DiMode::Static,
	                          const std::vector<uint8_t>& dis = {},
	                          int follow_after = 0)
		: port_(port), coils_(coils), di_mode_(di_mode), dis_(dis),
		  follow_after_(follow_after), running_(false) {}

	~ModbusTestServer() { join(); }

	void start() {
		thread_ = std::thread(&ModbusTestServer::run, this);
		for (int i = 0; i < 100 && !running_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
		require(running_, "Modbus 测试服务启动失败");
	}

	void join() {
		if (thread_.joinable()) thread_.join();
	}

private:
	void run() {
		modbus_t* ctx = modbus_new_tcp("127.0.0.1", port_);
		if (ctx == nullptr) return;
		modbus_mapping_t* mapping = modbus_mapping_new(16, 16, 16, 16);
		if (mapping == nullptr) { modbus_free(ctx); return; }
		for (std::size_t i = 0; i < coils_.size() && i < 16; ++i) {
			mapping->tab_bits[i] = coils_[i];
		}
		for (std::size_t i = 0; i < dis_.size() && i < 16; ++i) {
			mapping->tab_input_bits[i] = dis_[i];
		}
		int socket = modbus_tcp_listen(ctx, 1);
		if (socket < 0) { modbus_mapping_free(mapping); modbus_free(ctx); return; }
		running_ = true;
		if (modbus_tcp_accept(ctx, &socket) >= 0) {
			uint8_t query[MODBUS_TCP_MAX_ADU_LENGTH];
			uint8_t stale_bits[16] = {0};
			int lag_remaining = follow_after_;
			long replies = 0;
			while (true) {
				int size = modbus_receive(ctx, query);
				if (size <= 0) break;
				const uint8_t fc = (size > 7) ? query[7] : 0;
				if (di_mode_ == DiMode::DoReadLag && fc == 0x05 && lag_remaining != 0) {
					for (int i = 0; i < 16; ++i) stale_bits[i] = mapping->tab_bits[i];
				}
				if (di_mode_ == DiMode::DoReadLag && fc == 0x01 && lag_remaining != 0) {
					uint8_t fresh[16];
					for (int i = 0; i < 16; ++i) {
						fresh[i] = mapping->tab_bits[i];
						mapping->tab_bits[i] = stale_bits[i];
					}
					const int rc = modbus_reply(ctx, query, size, mapping);
					for (int i = 0; i < 16; ++i) mapping->tab_bits[i] = fresh[i];
					if (rc < 0) break;
					if (lag_remaining > 0) --lag_remaining;
					continue;
				}
				if (modbus_reply(ctx, query, size, mapping) < 0) break;
				++replies;
				const bool follow =
					di_mode_ == DiMode::FollowDo ||
					di_mode_ == DiMode::FollowInverted ||
					(di_mode_ == DiMode::FollowAfter && follow_after_ > 0 &&
					 replies >= follow_after_);
				if (follow) {
					for (int i = 0; i < 8; ++i) {
						mapping->tab_input_bits[i] =
							di_mode_ == DiMode::FollowInverted
								? (mapping->tab_bits[i] ? 0 : 1)
								: mapping->tab_bits[i];
					}
				}
				if (di_mode_ == DiMode::CloseAfterDoRead && fc == 0x01) {
					break;
				}
			}
		}
		modbus_close(ctx);
		modbus_mapping_free(mapping);
		modbus_free(ctx);
	}

	int port_;
	std::vector<uint8_t> coils_;
	DiMode di_mode_;
	std::vector<uint8_t> dis_;
	int follow_after_;
	std::atomic<bool> running_;
	std::thread thread_;
};

ControlConfig make_tcp_control(int port) {
	ControlConfig config;
	config.slave_id = 1;
	config.port_name = "127.0.0.1:" + std::to_string(port);
	config.port_settings = "tcp";
	config.confirm_poll_interval_ms = 10;
	return config;
}

std::string read_text_file(const std::string& path) {
	std::ifstream in(path.c_str());
	std::ostringstream text;
	text << in.rdbuf();
	return text.str();
}

bool wait_until(const std::function<bool()>& pred, int timeout_ms) {
	const auto deadline = std::chrono::steady_clock::now() +
	                      std::chrono::milliseconds(timeout_ms);
	while (std::chrono::steady_clock::now() < deadline) {
		if (pred()) return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	return pred();
}

std::string linkage_test_config_json() {
	return R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "a", "type": "uint16", "offset": 0}]
				}]
			}]
		}],
		"control": {
			"port_label": "ctl",
			"port_name": "127.0.0.1:1503",
			"port_settings": "tcp",
			"slave_id": 1,
			"do_channels": [{"do_no": 0, "name": "fan"}]
		},
		"alarm": [
			{"code": 1001, "name": "fan_on_a", "tag": "a", "delay": 0,
			 "condition": {"type": "limit", "max": 20},
			 "linkage": {"do_no": 0, "target": true, "restore": true}},
			{"code": 1002, "name": "fan_on_b", "tag": "a", "delay": 0,
			 "condition": {"type": "limit", "min": 10},
			 "linkage": {"do_no": 0, "target": true, "restore": true}}
		]
	})json";
}

void test_control_di_confirm_timeout() {
	const int port = 16548;
	ModbusTestServer server(port);
	server.start();

	ControlConfig config;
	config.slave_id = 1;
	config.port_name = "127.0.0.1:" + std::to_string(port);
	config.port_settings = "tcp";
	config.confirm_poll_interval_ms = 10;
	DOChannelConfig channel;
	channel.do_no = 0;
	channel.confirm_di = 0;
	channel.confirm_value = 1;
	channel.confirm_timeout_ms = 80;
	config.do_channels.push_back(channel);

	ControlLoop loop;
	std::string error;
	require(loop.start(config, error), "控制测试服务连接失败: " + error);
	ControlRequest request;
	request.do_no = 0;
	request.target = true;
	ControlResult result = loop.execute(request);
	require(!result.ok && result.err_code == ControlError::ConfirmTimeout,
			"DI 不到位未返回 ConfirmTimeout");
	loop.stop();
	server.join();
}

void test_do_poll_reads_coils() {
	const int port = 16549;
	ModbusTestServer server(port, {1, 0, 1});
	server.start();

	ControlConfig config;
	config.slave_id = 1;
	config.port_name = "127.0.0.1:" + std::to_string(port);
	config.port_settings = "tcp";

	ControlLoop loop;
	std::string error;
	require(loop.start(config, error), "DO 回读测试连接失败: " + error);
	require(loop.do_state(0).quality == Quality::Bad, "启动后 DO 缓存应为 Bad");

	loop.poll_do();
	require(loop.do_state(0).quality == Quality::Good && loop.do_state(0).value,
			"DO0 回读值错误");
	require(loop.do_state(1).quality == Quality::Good && !loop.do_state(1).value,
			"DO1 回读值错误");
	require(loop.do_state(2).value, "DO2 回读值错误");
	require(loop.do_state(7).quality == Quality::Good && !loop.do_state(7).value,
			"DO7 回读值错误");

	loop.stop();
	server.join();
}

void test_power_on_last_restore() {
	const int port = 16550;
	ModbusTestServer server(port);
	server.start();

	const std::string state_path = "sitekeeper_do_state_test.txt";
	{
		std::ofstream out(state_path.c_str(), std::ios::trunc);
		out << "0=1\n1=0\n";
	}

	ControlConfig config;
	config.slave_id = 1;
	config.port_name = "127.0.0.1:" + std::to_string(port);
	config.port_settings = "tcp";
	DOChannelConfig ch0;
	ch0.do_no = 0;
	ch0.power_on = "last";
	config.do_channels.push_back(ch0);
	DOChannelConfig ch1;
	ch1.do_no = 1;
	ch1.power_on = "last";
	config.do_channels.push_back(ch1);
	DOChannelConfig ch2;
	ch2.do_no = 2;
	ch2.power_on = "on";
	config.do_channels.push_back(ch2);

	ControlLoop loop;
	loop.set_state_path(state_path);
	std::string error;
	require(loop.start(config, error), "上电恢复测试连接失败: " + error);
	loop.poll_do();
	require(loop.do_state(0).value, "power_on=last 未恢复闭合状态");
	require(!loop.do_state(1).value, "power_on=last 未恢复断开状态");
	require(loop.do_state(2).value, "power_on=on 未闭合");
	loop.stop();
	server.join();
	std::remove(state_path.c_str());
}

void test_control_execute_matrix() {
	const int port = 16551;
	ModbusTestServer server(port, {}, ModbusTestServer::DiMode::FollowDo);
	server.start();

	ControlConfig config = make_tcp_control(port);
	DOChannelConfig ch0;                       // 无反馈
	ch0.do_no = 0;
	config.do_channels.push_back(ch0);
	DOChannelConfig ch1;                       // 反馈 on：吸合期望 DI=1
	ch1.do_no = 1;
	ch1.confirm_di = 1;
	ch1.confirm_value = 1;
	ch1.confirm_timeout_ms = 300;
	config.do_channels.push_back(ch1);

	const std::string state_path = "sitekeeper_do_state_matrix.txt";
	std::remove(state_path.c_str());

	ControlLoop loop;
	loop.set_state_path(state_path);
	std::string error;
	require(loop.start(config, error), "执行矩阵连接失败: " + error);

	ControlRequest request;
	request.do_no = 0;
	request.target = true;                     // 无反馈：开
	ControlResult result = loop.execute(request);
	require(result.ok && result.err_code == ControlError::None && result.actual_di == -1,
			"无反馈通道开失败");
	require(loop.do_state(0).quality == Quality::Good && loop.do_state(0).value,
			"无反馈通道 DO 缓存未更新");
	request.target = false;                    // 无反馈：关
	result = loop.execute(request);
	require(result.ok && !loop.do_state(0).value, "无反馈通道关失败");

	request.do_no = 7;                         // 未配置通道
	result = loop.execute(request);
	require(!result.ok && result.err_code == ControlError::NoChannel,
			"未配置通道未返回 NoChannel");

	request.do_no = 1;
	request.target = true;                     // 反馈 on：开
	result = loop.execute(request);
	require(result.ok && result.actual_di == 1, "反馈通道开确认失败");
	require(loop.do_state(1).quality == Quality::Good && loop.do_state(1).value,
			"反馈通道 DO 缓存未更新");
	require(read_text_file(state_path).find("1=1") != std::string::npos,
			"DO 开状态未落盘");
	request.target = false;                    // 反馈 on：关（期望反值 0）
	result = loop.execute(request);
	require(result.ok && result.actual_di == 0, "反馈通道关确认失败");
	require(read_text_file(state_path).find("1=0") != std::string::npos,
			"DO 关状态未落盘");

	loop.stop();
	server.join();
	std::remove(state_path.c_str());
}

void test_control_confirm_status_off() {
	const int port = 16552;
	ModbusTestServer server(port, {}, ModbusTestServer::DiMode::FollowInverted);
	server.start();

	ControlConfig config = make_tcp_control(port);
	DOChannelConfig ch;                        // status=off：吸合期望 DI=0，断开期望 DI=1
	ch.do_no = 2;
	ch.confirm_di = 2;
	ch.confirm_value = 0;
	ch.confirm_timeout_ms = 300;
	config.do_channels.push_back(ch);

	ControlLoop loop;
	std::string error;
	require(loop.start(config, error), "反相反馈连接失败: " + error);

	ControlRequest request;
	request.do_no = 2;
	request.target = true;
	ControlResult result = loop.execute(request);
	require(result.ok && result.actual_di == 0, "status=off 通道开确认失败");
	request.target = false;
	result = loop.execute(request);
	require(result.ok && result.actual_di == 1, "status=off 通道关确认失败");

	loop.stop();
	server.join();
}

void test_control_feedback_already_satisfied() {
	const int port = 16553;
	ModbusTestServer server(port, {}, ModbusTestServer::DiMode::Static, {1});
	server.start();

	ControlConfig config = make_tcp_control(port);
	DOChannelConfig ch;
	ch.do_no = 0;
	ch.confirm_di = 0;
	ch.confirm_value = 1;
	ch.confirm_timeout_ms = 300;
	config.do_channels.push_back(ch);

	ControlLoop loop;
	std::string error;
	require(loop.start(config, error), "已满足反馈连接失败: " + error);

	ControlRequest request;
	request.do_no = 0;
	request.target = true;
	ControlResult result = loop.execute(request);
	require(result.ok && result.actual_di == 1, "反馈已满足时应立即成功");

	loop.stop();
	server.join();
}

void test_control_di_read_failed() {
	const int port = 16554;
	ModbusTestServer server(port, {}, ModbusTestServer::DiMode::CloseAfterDoRead);
	server.start();

	ControlConfig config = make_tcp_control(port);
	DOChannelConfig ch;                        // 写后回读成功即断连，DI 确认阶段读失败
	ch.do_no = 5;
	ch.confirm_di = 5;
	ch.confirm_value = 1;
	ch.confirm_timeout_ms = 100;
	config.do_channels.push_back(ch);

	ControlLoop loop;
	std::string error;
	require(loop.start(config, error), "读失败场景连接失败: " + error);

	ControlRequest request;
	request.do_no = 5;
	request.target = true;
	ControlResult result = loop.execute(request);
	require(!result.ok && result.err_code == ControlError::DiReadFailed,
			"从站断连未返回 DiReadFailed");

	loop.stop();
	server.join();
}

void test_control_delayed_confirm() {
	const int port = 16555;
	ModbusTestServer server(port, {}, ModbusTestServer::DiMode::FollowAfter, {}, 3);
	server.start();

	ControlConfig config = make_tcp_control(port);
	DOChannelConfig ch;
	ch.do_no = 4;
	ch.confirm_di = 4;
	ch.confirm_value = 1;
	ch.confirm_timeout_ms = 500;
	config.do_channels.push_back(ch);

	ControlLoop loop;
	std::string error;
	require(loop.start(config, error), "延迟确认连接失败: " + error);

	ControlRequest request;
	request.do_no = 4;
	request.target = true;
	ControlResult result = loop.execute(request);
	require(result.ok && result.actual_di == 1, "延迟到达的反馈未确认成功");

	loop.stop();
	server.join();
}

void test_control_model_4ch() {
	const int port = 16556;
	ModbusTestServer server(port);
	server.start();

	ControlConfig config = make_tcp_control(port);
	config.model = "ZQWL-IO-CN1R4";
	DOChannelConfig ch3;
	ch3.do_no = 3;
	config.do_channels.push_back(ch3);
	DOChannelConfig ch4;
	ch4.do_no = 4;
	config.do_channels.push_back(ch4);

	ControlLoop loop;
	std::string error;
	require(loop.start(config, error), "4 路型号连接失败: " + error);

	ControlRequest request;
	request.do_no = 3;
	request.target = true;
	ControlResult result = loop.execute(request);
	require(result.ok && loop.do_state(3).value, "4 路型号 DO3 操作失败");

	request.do_no = 4;
	result = loop.execute(request);
	require(!result.ok && result.err_code == ControlError::DoWriteFailed,
			"4 路型号 DO4 越界未返回 DoWriteFailed");

	loop.poll_di();
	require(loop.di(3).quality == Quality::Good, "4 路型号 DI 读回失败");

	loop.stop();
	server.join();
}

void test_control_config_nc_and_confirm() {
	const std::string path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "a", "type": "uint16", "offset": 0}]
				}]
			}]
		}],
		"control": {
			"port_label": "ctl",
			"port_name": "127.0.0.1:1503",
			"port_settings": "tcp",
			"slave_id": 1,
			"do_channels": [
				{"do_no": 0, "name": "fan", "nc": true, "power_on": "on",
				 "status": {"1": "运行", "0": "停止"}},
				{"do_no": 1, "name": "pump", "confirm": {"di": 2, "status": "off"}}
			],
			"di_channels": [{"di_no": 2, "name": "fb"}]
		}
	})json");

	ModbusConfig config;
	std::string error;
	require(config.load_config(path, error), "含 nc 的控制配置加载失败: " + error);
	require(config.has_control(), "control 节未识别");
	const ControlConfig& ctl = config.control();
	require(ctl.do_channels.size() == 2, "DO 通道数量错误");
	require(ctl.do_channels[0].nc && ctl.do_channels[0].power_on == "on",
			"nc / power_on 解析错误");
	require(ctl.do_channels[0].on_text == "运行" && ctl.do_channels[0].off_text == "停止",
			"DO status 文本解析错误");
	require(!ctl.do_channels[1].nc, "nc 缺省值应为 false");
	require(ctl.do_channels[1].confirm_di == 2 && ctl.do_channels[1].confirm_value == 0,
			"confirm 对象解析错误");
	std::remove(path.c_str());

	const std::string bad_status = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "a", "type": "uint16", "offset": 0}]
				}]
			}]
		}],
		"control": {
			"port_label": "ctl",
			"port_name": "127.0.0.1:1503",
			"port_settings": "tcp",
			"slave_id": 1,
			"do_channels": [{"do_no": 0, "confirm": {"di": 0, "status": "bad"}}],
			"di_channels": [{"di_no": 0}]
		}
	})json");
	ModbusConfig bad_status_config;
	require(!bad_status_config.load_config(bad_status, error),
			"confirm.status 非法未被拒绝");
	std::remove(bad_status.c_str());

	const std::string bad_di = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "a", "type": "uint16", "offset": 0}]
				}]
			}]
		}],
		"control": {
			"port_label": "ctl",
			"port_name": "127.0.0.1:1503",
			"port_settings": "tcp",
			"slave_id": 1,
			"do_channels": [{"do_no": 0, "confirm": {"di": 3, "status": "on"}}],
			"di_channels": [{"di_no": 0}]
		}
	})json");
	ModbusConfig bad_di_config;
	require(!bad_di_config.load_config(bad_di, error),
			"confirm.di 未在 di_channels 定义未被拒绝");
	std::remove(bad_di.c_str());
}

void test_alarm_linkage_do_conflict() {
	auto make_json = [](bool target2, bool enable2) -> std::string {
		return std::string(R"json({
			"ports": [{
				"port_label": "test",
				"port_name": "127.0.0.1:1502",
				"port_settings": "tcp",
				"channels": [{
					"name": "meter",
					"slave_id": 1,
					"blocks": [{
						"start_addr": 0,
						"length": 1,
						"registers": [{"name": "a", "type": "uint16", "offset": 0}]
					}]
				}]
			}],
			"control": {
				"port_label": "ctl",
				"port_name": "127.0.0.1:1503",
				"port_settings": "tcp",
				"slave_id": 1,
				"do_channels": [{"do_no": 0, "name": "fan"}]
			},
			"alarm": [
				{"code": 1001, "name": "fan_on", "tag": "a", "delay": 0,
				 "condition": {"type": "limit", "max": 20},
				 "linkage": {"do_no": 0, "target": true}},
				{"code": 1002, "name": "fan_cmd", "tag": "a", "delay": 0,
				 "enable": )json") +
		       (enable2 ? "true" : "false") +
		       R"json(, "condition": {"type": "limit", "min": 10},
				 "linkage": {"do_no": 0, "target": )json" +
		       (target2 ? "true" : "false") + R"json(}}
			]
		})json";
	};

	std::string error;
	const std::string conflict_path = write_temp_config(make_json(false, true));
	ModbusConfig conflict;
	require(!conflict.load_config(conflict_path, error),
			"同 DO 相反 target 的启用规则未被拒绝");
	require(!error.empty(), "冲突错误信息为空");
	std::remove(conflict_path.c_str());

	const std::string same_path = write_temp_config(make_json(true, true));
	ModbusConfig same;
	require(same.load_config(same_path, error),
			"同 DO 相同 target 的规则被错误拒绝: " + error);
	std::remove(same_path.c_str());

	const std::string disabled_path = write_temp_config(make_json(false, false));
	ModbusConfig disabled;
	require(disabled.load_config(disabled_path, error),
			"停用规则的相反 target 不应参与冲突检查: " + error);
	std::remove(disabled_path.c_str());
}

void test_control_readback_lag_retry() {
	const int port = 16560;
	ModbusTestServer server(port, {}, ModbusTestServer::DiMode::DoReadLag, {}, 2);
	server.start();

	ControlConfig config = make_tcp_control(port);
	DOChannelConfig ch;
	ch.do_no = 0;
	config.do_channels.push_back(ch);

	const std::string state_path = "sitekeeper_do_state_readback.txt";
	std::remove(state_path.c_str());

	ControlLoop loop;
	loop.set_state_path(state_path);
	std::string error;
	require(loop.start(config, error), "回读滞后连接失败: " + error);

	ControlRequest request;
	request.do_no = 0;
	request.target = true;
	request.manual = true;
	const ControlResult result = loop.execute(request);
	require(result.ok, "回读短暂滞后未重试成功");
	require(loop.manual_override_until(0) > 0, "人工命令未开启优先窗口");
	require(read_text_file(state_path).find("0=1") != std::string::npos,
			"写成功状态未落盘");

	loop.stop();
	server.join();
	std::remove(state_path.c_str());
}

void test_control_readback_fail_keeps_intent() {
	const int port = 16561;
	ModbusTestServer server(port, {}, ModbusTestServer::DiMode::DoReadLag, {}, -1);
	server.start();

	ControlConfig config = make_tcp_control(port);
	DOChannelConfig ch;
	ch.do_no = 0;
	config.do_channels.push_back(ch);

	const std::string state_path = "sitekeeper_do_state_readback_fail.txt";
	std::remove(state_path.c_str());

	ControlLoop loop;
	loop.set_state_path(state_path);
	std::string error;
	require(loop.start(config, error), "回读失败场景连接失败: " + error);

	ControlRequest request;
	request.do_no = 0;
	request.target = true;
	request.manual = true;
	const ControlResult result = loop.execute(request);
	require(!result.ok && result.err_code == ControlError::DoReadbackFailed,
			"持续回读滞后未返回 DoReadbackFailed");
	require(loop.manual_override_until(0) > 0, "回读失败时人工窗口应已开启");
	require(read_text_file(state_path).find("0=1") != std::string::npos,
			"回读失败时写成功状态应已落盘");
	require(loop.do_state(0).value, "回读失败时缓存应保留写入目标值");
	require(loop.do_state(0).quality == Quality::Timeout,
			"回读不一致时该路质量应置 Timeout");

	loop.stop();
	server.join();
	std::remove(state_path.c_str());
}

void test_control_read_not_blocked_by_confirm() {
	const int port = 16562;
	ModbusTestServer server(port);
	server.start();

	ControlConfig config = make_tcp_control(port);
	DOChannelConfig ch;
	ch.do_no = 0;
	ch.confirm_di = 0;
	ch.confirm_value = 1;
	ch.confirm_timeout_ms = 600;
	config.do_channels.push_back(ch);

	ControlLoop loop;
	std::string error;
	require(loop.start(config, error), "锁解耦连接失败: " + error);

	ControlRequest request;
	request.do_no = 0;
	request.target = true;
	ControlResult result;
	std::thread worker([&loop, &request, &result] { result = loop.execute(request); });

	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	const auto begin = std::chrono::steady_clock::now();
	(void)loop.di(0);
	(void)loop.do_state(0);
	(void)loop.logical_do(0);
	(void)loop.do_mask();
	const long cost = static_cast<long>(
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now() - begin).count());

	worker.join();
	require(cost < 200, "确认期间缓存读取被阻塞: " + std::to_string(cost) + "ms");
	require(!result.ok && result.err_code == ControlError::ConfirmTimeout,
			"确认超时应返回 ConfirmTimeout");

	loop.stop();
	server.join();
}

void test_linkage_restore_manual_window() {
	const std::string path = write_temp_config(linkage_test_config_json());
	ModbusConfig config;
	std::string error;
	require(config.load_config(path, error), "联动配置加载失败: " + error);

	std::atomic<int> on_calls(0);
	std::atomic<int> off_calls(0);
	std::atomic<bool> do_value(false);
	std::atomic<bool> manual(false);

	auto executor = [&](const ControlRequest& request) {
		ControlResult result;
		result.cmd_id = request.cmd_id;
		if (request.target) {
			++on_calls;
		} else {
			++off_calls;
		}
		do_value = request.target;
		result.ok = true;
		return result;
	};
	auto read_do = [&](uint8_t) {
		ControlIoValue value;
		value.value = do_value.load();
		value.quality = Quality::Good;
		return value;
	};
	auto manual_check = [&](uint8_t) { return manual.load(); };

	LinkageController linkage;
	require(linkage.start(config, executor, read_do, manual_check, error),
			"联动启动失败: " + error);

	AlarmState state;
	state.rule_index = 0;
	state.level = AlarmLevel::High;
	linkage.on_alarm(state);
	require(wait_until([&] { return on_calls.load() >= 1; }, 2000),
			"报警联动动作未下发");

	manual = true;
	state.level = AlarmLevel::None;
	linkage.on_alarm(state);
	std::this_thread::sleep_for(std::chrono::milliseconds(1200));
	require(off_calls.load() == 0, "人工优先窗口内复位被执行");

	manual = false;
	require(wait_until([&] { return off_calls.load() >= 1; }, 2000),
			"窗口到期后未补发复位");
	std::this_thread::sleep_for(std::chrono::milliseconds(700));
	require(off_calls.load() == 1, "复位成功后重复下发");

	linkage.stop();
	std::remove(path.c_str());
}

void test_linkage_same_do_restore_guard() {
	const std::string path = write_temp_config(linkage_test_config_json());
	ModbusConfig config;
	std::string error;
	require(config.load_config(path, error), "联动配置加载失败: " + error);

	std::atomic<int> on_calls(0);
	std::atomic<int> off_calls(0);
	std::atomic<bool> do_value(false);

	auto executor = [&](const ControlRequest& request) {
		ControlResult result;
		result.cmd_id = request.cmd_id;
		if (request.target) {
			++on_calls;
		} else {
			++off_calls;
		}
		do_value = request.target;
		result.ok = true;
		return result;
	};
	auto read_do = [&](uint8_t) {
		ControlIoValue value;
		value.value = do_value.load();
		value.quality = Quality::Good;
		return value;
	};

	LinkageController linkage;
	require(linkage.start(config, executor, read_do,
	                      LinkageController::ManualCheck(), error),
			"联动启动失败: " + error);

	AlarmState state;
	state.rule_index = 0;
	state.level = AlarmLevel::High;
	linkage.on_alarm(state);
	require(wait_until([&] { return on_calls.load() >= 1; }, 2000),
			"规则A动作未下发");

	state.rule_index = 1;                 // 同 DO 规则B同处告警
	linkage.on_alarm(state);

	state.rule_index = 0;                 // 规则A恢复：复位应暂缓
	state.level = AlarmLevel::None;
	linkage.on_alarm(state);
	std::this_thread::sleep_for(std::chrono::milliseconds(1200));
	require(off_calls.load() == 0, "同 DO 仍有告警时复位被提前执行");

	state.rule_index = 1;                 // 规则B恢复后才允许复位
	linkage.on_alarm(state);
	require(wait_until([&] { return off_calls.load() >= 1; }, 2000),
			"最后一条告警恢复后未执行复位");
	std::this_thread::sleep_for(std::chrono::milliseconds(700));
	require(off_calls.load() == 1, "复位重复下发");

	linkage.stop();
	std::remove(path.c_str());
}

void test_linkage_failure_backoff() {
	const std::string path = write_temp_config(linkage_test_config_json());
	ModbusConfig config;
	std::string error;
	require(config.load_config(path, error), "联动配置加载失败: " + error);

	std::atomic<int> calls(0);
	std::atomic<bool> do_value(false);

	auto executor = [&](const ControlRequest& request) {
		ControlResult result;
		result.cmd_id = request.cmd_id;
		const int n = ++calls;
		if (n == 1) {
			result.ok = false;
			result.err_code = ControlError::DoWriteFailed;
			return result;
		}
		do_value = request.target;
		result.ok = true;
		return result;
	};
	auto read_do = [&](uint8_t) {
		ControlIoValue value;
		value.value = do_value.load();
		value.quality = Quality::Good;
		return value;
	};

	LinkageController linkage;
	require(linkage.start(config, executor, read_do,
	                      LinkageController::ManualCheck(), error),
			"联动启动失败: " + error);

	AlarmState state;
	state.rule_index = 0;
	state.level = AlarmLevel::High;
	linkage.on_alarm(state);
	require(wait_until([&] { return calls.load() >= 1; }, 2000),
			"首次联动动作未下发");

	std::this_thread::sleep_for(std::chrono::milliseconds(1200));
	require(calls.load() == 1, "失败后未按 2s 退避，提前重试");

	require(wait_until([&] { return calls.load() >= 2; }, 2500),
			"退避到期后未重试");
	require(do_value.load(), "重试成功后 DO 未到位");
	std::this_thread::sleep_for(std::chrono::milliseconds(700));
	require(calls.load() == 2, "成功后仍重复下发");

	linkage.stop();
	std::remove(path.c_str());
}

void test_api_ctl_power_nc_matrix() {
	const std::string path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "a", "type": "uint16", "offset": 0}]
				}]
			}]
		}],
		"control": {
			"port_label": "ctl",
			"port_name": "127.0.0.1:1503",
			"port_settings": "tcp",
			"slave_id": 1,
			"do_channels": [
				{"do_no": 0, "name": "d0"},
				{"do_no": 1, "name": "d1", "nc": true}
			]
		}
	})json");

	ModbusConfig config;
	std::string error;
	require(config.load_config(path, error), "API 测试配置加载失败: " + error);
	CompiledTags compiled;
	require(compile_tags(config, compiled, error), "API 测试点表编译失败: " + error);

	struct CtlCall { int do_no; bool target; };
	std::vector<CtlCall> calls;
	ApiConfig api_config;
	api_config.port = 16557;

	ApiServer api;
	require(api.start(api_config, compiled, config,
			[] { return std::vector<PointValue>(); },
			[&calls](const ControlRequest& request) {
				calls.push_back(CtlCall{request.do_no, request.target});
				ControlResult result;
				result.ok = true;
				return result;
			},
			nullptr, path, error), "API 启动失败: " + error);

	httplib::Client client("127.0.0.1", api_config.port);
	client.set_connection_timeout(2, 0);
	client.set_read_timeout(2, 0);

	auto post = [&client](const std::string& body) {
		return client.Post("/api/v1/control", body, "application/json");
	};

	auto response = post(R"({"cmd_id":"m1","do":0,"power":"on"})");
	require(response && response->status == 200, "ctl do0 on 请求失败");
	const std::string m1_body = response->body;
	require(calls.size() == 1 && calls[0].do_no == 0 && calls[0].target,
			"nc=false 时 power=on 应写线圈 1");
	require(nlohmann::json::parse(m1_body)["Status"] == "done", "ctl 回执状态错误");

	response = post(R"({"cmd_id":"m2","do":0,"power":"off"})");
	require(response && response->status == 200, "ctl do0 off 请求失败");
	require(calls.size() == 2 && calls[1].do_no == 0 && !calls[1].target,
			"nc=false 时 power=off 应写线圈 0");

	response = post(R"({"cmd_id":"m3","do":1,"power":"on"})");
	require(response && response->status == 200, "ctl do1 on 请求失败");
	require(calls.size() == 3 && calls[2].do_no == 1 && calls[2].target,
			"nc=true 时 power=on 应传逻辑开（换算在 ControlLoop）");

	response = post(R"({"cmd_id":"m4","do":1,"power":"off"})");
	require(response && response->status == 200, "ctl do1 off 请求失败");
	require(calls.size() == 4 && calls[3].do_no == 1 && !calls[3].target,
			"nc=true 时 power=off 应传逻辑关（换算在 ControlLoop）");

	response = post(R"({"cmd_id":"m1","do":0,"power":"on"})");
	require(response && response->status == 200 && response->body == m1_body,
			"同 cmd_id 同参数未返回缓存回执");
	require(calls.size() == 4, "幂等重发触发了重复执行");

	response = post(R"({"cmd_id":"m1","do":0,"power":"off"})");
	require(response && response->status == 409, "同 cmd_id 异参数未返回 409");

	response = post(R"({"cmd_id":"x1","do":0,"power":"1"})");
	require(response && response->status == 400, "非法 power 未返回 400");
	response = post(R"({"cmd_id":"x2","do":8,"power":"on"})");
	require(response && response->status == 400, "越界 do 未返回 400");
	response = post(R"({"do":0,"power":"on"})");
	require(response && response->status == 400, "缺失 cmd_id 未返回 400");
	require(calls.size() == 4, "非法请求不应执行");

	api.stop();
	std::remove(path.c_str());

	// 无执行器（控制未运行）→ 503
	const std::string path2 = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "a", "type": "uint16", "offset": 0}]
				}]
			}]
		}]
	})json");
	ModbusConfig config2;
	require(config2.load_config(path2, error), "无控制配置加载失败: " + error);
	CompiledTags compiled2;
	require(compile_tags(config2, compiled2, error), "无控制点表编译失败: " + error);

	ApiConfig api_config2;
	api_config2.port = 16558;
	ApiServer api2;
	require(api2.start(api_config2, compiled2, config2,
			[] { return std::vector<PointValue>(); },
			ApiServer::Executor(), nullptr, path2, error), "API2 启动失败: " + error);

	httplib::Client client2("127.0.0.1", api_config2.port);
	client2.set_connection_timeout(2, 0);
	client2.set_read_timeout(2, 0);
	auto response2 = client2.Post("/api/v1/control",
			R"({"cmd_id":"n1","do":0,"power":"on"})", "application/json");
	require(response2 && response2->status == 503, "控制未运行未返回 503");
	require(response2->body.find("control not running") != std::string::npos,
			"控制未运行错误文案错误");

	api2.stop();
	std::remove(path2.c_str());
}

void test_api_sse_initial_snapshot() {
	const std::string path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"name": "meter",
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "a", "type": "uint16", "offset": 0}]
				}]
			}]
		}]
	})json");
	ModbusConfig config;
	std::string error;
	require(config.load_config(path, error), "SSE 配置加载失败: " + error);
	CompiledTags compiled;
	require(compile_tags(config, compiled, error), "SSE 点表编译失败: " + error);

	ApiConfig api_config;
	api_config.port = 16563;
	ApiServer api;
	require(api.start(api_config, compiled, config,
			[] {
				std::vector<PointValue> values(1);
				values[0].quality = Quality::Good;
				values[0].value = 12.5;
				values[0].ts_ms = 1;
				return values;
			},
			ApiServer::Executor(), nullptr, path, error), "SSE API 启动失败: " + error);

	httplib::Client client("127.0.0.1", api_config.port);
	client.set_connection_timeout(2, 0);
	client.set_read_timeout(3, 0);

	std::string received;
	client.Get("/api/v1/stream", [&received](const char* data, size_t length) {
		received.append(data, length);
		return received.find("\n\n") == std::string::npos;   // 收到首帧即断开
	});
	require(received.find("event: snap") != std::string::npos,
			"SSE 首帧不是快照");
	require(received.find("12.5") != std::string::npos,
			"SSE 首帧快照不含点位值");

	api.stop();
	std::remove(path.c_str());
}

void test_config_block_address_range() {
	std::string error;
	const std::string bad_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"slave_id": 1,
				"blocks": [{
					"start_addr": 65530,
					"length": 10,
					"registers": [{"name": "v", "type": "uint16", "offset": 0}]
				}]
			}]
		}]
	})json");
	ModbusConfig bad;
	require(!bad.load_config(bad_path, error), "地址越界的 block 未被拒绝");
	require(error.find("越界") != std::string::npos,
			"地址越界错误信息不符: " + error);
	std::remove(bad_path.c_str());

	const std::string ok_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"slave_id": 1,
				"blocks": [{
					"start_addr": 65530,
					"length": 6,
					"registers": [{"name": "v", "type": "uint16", "offset": 0}]
				}]
			}]
		}]
	})json");
	ModbusConfig ok;
	require(ok.load_config(ok_path, error), "地址上界内配置应合法: " + error);
	std::remove(ok_path.c_str());
}

void test_tag_name_conflicts() {
	std::string error;

	const std::string dup_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 4,
					"registers": [
						{"name": "v", "type": "uint16", "offset": 0},
						{"name": "v", "type": "uint16", "offset": 2}
					]
				}]
			}]
		}]
	})json");
	ModbusConfig dup;
	require(dup.load_config(dup_path, error), "重名配置加载阶段不应失败: " + error);
	CompiledTags dup_tags;
	require(!compile_tags(dup, dup_tags, error), "跨寄存器重名点位未被拒绝");
	require(error.find("重复") != std::string::npos, "重名错误信息不符: " + error);
	std::remove(dup_path.c_str());

	const std::string bit_name_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "s", "type": "uint16", "offset": 0,
						"bits": [{"bit": 0, "name": "a"}, {"bit": 1, "name": "a"}]}]
				}]
			}]
		}]
	})json");
	ModbusConfig bit_name;
	require(bit_name.load_config(bit_name_path, error),
			"bit 名重复配置加载阶段不应失败: " + error);
	CompiledTags bit_name_tags;
	require(!compile_tags(bit_name, bit_name_tags, error), "bit 名重复未被拒绝");
	require(error.find("bit 名称重复") != std::string::npos,
			"bit 名重复错误信息不符: " + error);
	std::remove(bit_name_path.c_str());

	const std::string bit_num_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "s", "type": "uint16", "offset": 0,
						"bits": [{"bit": 3, "name": "a"}, {"bit": 3, "name": "b"}]}]
				}]
			}]
		}]
	})json");
	ModbusConfig bit_num;
	require(bit_num.load_config(bit_num_path, error),
			"bit 号重复配置加载阶段不应失败: " + error);
	CompiledTags bit_num_tags;
	require(!compile_tags(bit_num, bit_num_tags, error), "bit 号重复未被拒绝");
	require(error.find("bit 3 重复定义") != std::string::npos,
			"bit 号重复错误信息不符: " + error);
	std::remove(bit_num_path.c_str());

	const std::string empty_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "", "type": "uint16", "offset": 0}]
				}]
			}]
		}]
	})json");
	ModbusConfig empty;
	require(empty.load_config(empty_path, error), "空名配置加载阶段不应失败: " + error);
	CompiledTags empty_tags;
	require(!compile_tags(empty, empty_tags, error), "空寄存器名未被拒绝");
	require(error.find("缺少 name") != std::string::npos,
			"空名错误信息不符: " + error);
	std::remove(empty_path.c_str());
}

void test_formula_nonfinite_quality() {
	RegisterConfig reg;
	reg.type = RegValueType::Uint16;
	reg.transform.type = TransformType::Formula;
	reg.transform.expression = "1/x";
	uint16_t words[2] = {0, 0};
	PointValue point;
	decode_register(reg, -1, words, point);
	require(point.quality == Quality::Bad, "除零公式结果质量应为 Bad");
	require_close(point.value, 0.0, 1e-9, "非法公式结果值应清零");
	require_close(point.raw, 0.0, 1e-9, "raw 应保留寄存器原值");

	const std::string path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "x", "type": "uint16", "offset": 0}]
				}]
			}]
		}],
		"formulas": [{
			"name": "inv",
			"expression": "1/x1",
			"inputs": {"x1": "x"}
		}]
	})json");
	ModbusConfig config;
	std::string error;
	require(config.load_config(path, error), "除零公式配置加载失败: " + error);
	CompiledTags compiled;
	require(compile_tags(config, compiled, error), "除零公式点表编译失败: " + error);

	SnapshotStore snap;
	AcquisitionFrame frame;
	frame.seq = 1;
	frame.ts_ms = 1000;
	frame.points.resize(1);
	frame.points[0].value = 0.0;
	frame.points[0].raw = 0.0;
	frame.points[0].ts_ms = 1000;
	frame.points[0].quality = Quality::Good;
	snap.apply(frame);

	evaluate_computed(compiled, snap);
	const PointValue out = snap.get(compiled.computed[0].id);
	require(out.quality == Quality::Bad, "计算点除零结果质量应为 Bad");
	require_close(out.value, 0.0, 1e-9, "计算点除零结果值应清零");
	std::remove(path.c_str());
}

void test_config_port_validation() {
	std::string error;

	const std::string empty_settings_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "p",
			"port_name": "127.0.0.1:1502",
			"channels": [{"slave_id": 1, "blocks": []}]
		}]
	})json");
	ModbusConfig empty_settings;
	require(!empty_settings.load_config(empty_settings_path, error),
			"空 port_settings 未被拒绝");
	std::remove(empty_settings_path.c_str());

	const std::string bad_tcp_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "p",
			"port_name": "127.0.0.1:1582abc",
			"port_settings": "tcp",
			"channels": [{"slave_id": 1, "blocks": []}]
		}]
	})json");
	ModbusConfig bad_tcp;
	require(!bad_tcp.load_config(bad_tcp_path, error), "TCP 非法地址未被拒绝");
	require(error.find("TCP 地址非法") != std::string::npos,
			"TCP 地址错误信息不符: " + error);
	std::remove(bad_tcp_path.c_str());

	const std::string fast_poll_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "p",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"poll_interval_ms": 10,
			"channels": [{"slave_id": 1, "blocks": []}]
		}]
	})json");
	ModbusConfig fast_poll;
	require(!fast_poll.load_config(fast_poll_path, error),
			"poll_interval_ms < 50 未被拒绝");
	require(error.find("poll_interval_ms") != std::string::npos,
			"poll_interval_ms 错误信息不符: " + error);
	std::remove(fast_poll_path.c_str());

	const std::string big_slave_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "p",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{"slave_id": 300, "blocks": []}]
		}]
	})json");
	ModbusConfig big_slave;
	require(!big_slave.load_config(big_slave_path, error), "slave_id=300 未被拒绝");
	std::remove(big_slave_path.c_str());

	const std::string bad_timeout_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "p",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"timeout_ms": 70000,
			"channels": [{"slave_id": 1, "blocks": []}]
		}]
	})json");
	ModbusConfig bad_timeout;
	require(!bad_timeout.load_config(bad_timeout_path, error),
			"timeout_ms 超范围未被拒绝");
	std::remove(bad_timeout_path.c_str());

	const std::string bad_rtu_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "p",
			"port_name": "COM3",
			"port_settings": "9600,8,X,1",
			"channels": [{"slave_id": 1, "blocks": []}]
		}]
	})json");
	ModbusConfig bad_rtu;
	require(!bad_rtu.load_config(bad_rtu_path, error), "非法 RTU 参数未被拒绝");
	std::remove(bad_rtu_path.c_str());

	const std::string rtu_path = write_temp_config(R"json({
		"ports": [{
			"port_label": "p",
			"port_name": "COM3",
			"port_settings": "460800,8,n,1",
			"timeout_ms": 2000,
			"channels": [{"slave_id": 247, "blocks": []}]
		}]
	})json");
	ModbusConfig rtu;
	require(rtu.load_config(rtu_path, error), "合法 RTU 配置加载失败: " + error);
	require(rtu.ports()[0].timeout_ms == 2000, "timeout_ms 解析错误");
	std::remove(rtu_path.c_str());
}

void test_formula_cache_and_cascade() {
	double r1 = 0.0;
	double r2 = 0.0;
	require(eval_formula("x1+x2", {{"x1", 1.0}, {"x2", 2.0}}, r1),
			"缓存求值 1 失败");
	require(eval_formula("x1+x2", {{"x1", 10.0}, {"x2", 20.0}}, r2),
			"缓存求值 2 失败");
	require_close(r1, 3.0, 1e-9, "缓存求值 1 结果错误");
	require_close(r2, 30.0, 1e-9, "缓存复用后变量未更新");

	const std::string path = write_temp_config(R"json({
		"ports": [{
			"port_label": "test",
			"port_name": "127.0.0.1:1502",
			"port_settings": "tcp",
			"channels": [{
				"slave_id": 1,
				"blocks": [{
					"start_addr": 0,
					"length": 1,
					"registers": [{"name": "a", "type": "uint16", "offset": 0}]
				}]
			}]
		}],
		"formulas": [
			{"name": "f1", "expression": "x1", "inputs": {"x1": "a"}},
			{"name": "f2", "expression": "x1*2", "inputs": {"x1": "f1"}}
		]
	})json");
	ModbusConfig config;
	std::string error;
	require(config.load_config(path, error), "级联配置加载阶段不应失败: " + error);
	CompiledTags compiled;
	require(!compile_tags(config, compiled, error), "公式间级联未被拒绝");
	require(error.find("不支持引用计算点") != std::string::npos,
			"级联错误信息不符: " + error);
	std::remove(path.c_str());
}

void run_test(const char* name, const std::function<void()>& test) {
	try {
		test();
		std::cout << "[PASS] " << name << "\n";
	} catch (const std::exception& e) {
		std::cerr << "[FAIL] " << name << ": " << e.what() << "\n";
		throw;
	}
}

} // namespace

int main() {
	try {
		run_test("JSON 配置解析与点表编译", test_json_config_and_tag_compiler);
		run_test("字节序解码与质量状态", test_byte_order_and_quality);
		run_test("公式表达式求值", test_formula_transform);
		run_test("边缘计算公式", test_computed_formula);
		run_test("报警规则触发、恢复与坏点冻结", test_alarm_rules_trigger_restore_and_freeze);
		run_test("报警延时确认", test_alarm_delay_confirm);
		run_test("控制失败路径", test_control_not_running_and_connection_failure);
		run_test("DI 确认超时", test_control_di_confirm_timeout);
		run_test("DO 状态周期回读", test_do_poll_reads_coils);
		run_test("上电恢复策略", test_power_on_last_restore);
		run_test("控制执行组合矩阵", test_control_execute_matrix);
		run_test("确认状态反相（status=off）", test_control_confirm_status_off);
		run_test("反馈已满足立即成功", test_control_feedback_already_satisfied);
		run_test("DI 读取失败", test_control_di_read_failed);
		run_test("DI 延迟到达确认", test_control_delayed_confirm);
		run_test("4 路型号通道边界", test_control_model_4ch);
		run_test("控制配置 nc/confirm 解析", test_control_config_nc_and_confirm);
		run_test("联动配置同 DO 冲突检测", test_alarm_linkage_do_conflict);
		run_test("写后回读滞后重试", test_control_readback_lag_retry);
		run_test("回读失败仍开窗落盘", test_control_readback_fail_keeps_intent);
		run_test("确认期间缓存读取不阻塞", test_control_read_not_blocked_by_confirm);
		run_test("联动人工窗口复位补发", test_linkage_restore_manual_window);
		run_test("联动同 DO 复位暂缓", test_linkage_same_do_restore_guard);
		run_test("联动失败退避重试", test_linkage_failure_backoff);
		run_test("API ctl power×nc 组合与幂等", test_api_ctl_power_nc_matrix);
		run_test("SSE 首帧快照", test_api_sse_initial_snapshot);
		run_test("block 地址越界校验", test_config_block_address_range);
		run_test("点位命名唯一性校验", test_tag_name_conflicts);
		run_test("公式结果非有限置 Bad", test_formula_nonfinite_quality);
		run_test("端口连接参数校验", test_config_port_validation);
		run_test("公式编译缓存与级联拒绝", test_formula_cache_and_cascade);
		return 0;
	} catch (...) {
		return 1;
	}
}
