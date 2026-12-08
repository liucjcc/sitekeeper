#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <modbus.h>

#include "alarm/AlarmEvaluator.h"
#include "bus/Decode.h"
#include "bus/Formula.h"
#include "control/ControlLoop.h"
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
	explicit ModbusTestServer(int port, const std::vector<uint8_t>& coils = std::vector<uint8_t>())
		: port_(port), coils_(coils), running_(false) {}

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
		int socket = modbus_tcp_listen(ctx, 1);
		if (socket < 0) { modbus_mapping_free(mapping); modbus_free(ctx); return; }
		running_ = true;
		if (modbus_tcp_accept(ctx, &socket) >= 0) {
			uint8_t query[MODBUS_TCP_MAX_ADU_LENGTH];
			while (true) {
				int size = modbus_receive(ctx, query);
				if (size <= 0) break;
				if (modbus_reply(ctx, query, size, mapping) < 0) break;
			}
		}
		modbus_close(ctx);
		modbus_mapping_free(mapping);
		modbus_free(ctx);
	}

	int port_;
	const std::vector<uint8_t> coils_;
	std::atomic<bool> running_;
	std::thread thread_;
};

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
		run_test("控制失败路径", test_control_not_running_and_connection_failure);
		run_test("DI 确认超时", test_control_di_confirm_timeout);
		run_test("DO 状态周期回读", test_do_poll_reads_coils);
		run_test("上电恢复策略", test_power_on_last_restore);
		return 0;
	} catch (...) {
		return 1;
	}
}
