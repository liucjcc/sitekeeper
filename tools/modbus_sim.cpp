// 本地调试用的 Modbus TCP 从站：127.0.0.1 上同时监听 1502 / 1503，
// 各模拟一个 slave，保持寄存器每收到一次请求就变化一点，
// 便于观察双端口采集与快照合并；客户端断开后可重连。
// 另带 8 路线圈(DO) + 8 路离散输入(DI)，DI 跟随 DO，用于控制回路回馈测试。
// slave 5 的 100 起始区按 demo 配置的 pdu1 布置（CDAB float），
// 电压按相位轮换 正常/超上限/低下限，用于告警触发与恢复联调。
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>

#include <modbus.h>

namespace {

void set_float_abcd(uint16_t* regs, float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    regs[0] = static_cast<uint16_t>(bits >> 16);
    regs[1] = static_cast<uint16_t>(bits & 0xFFFF);
}

void set_float_cdab(uint16_t* regs, float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    regs[0] = static_cast<uint16_t>(bits & 0xFFFF);
    regs[1] = static_cast<uint16_t>(bits >> 16);
}

struct SlaveSpec {
    int      tcp_port;
    uint16_t status_base;    // 状态位起始值
    uint16_t temp_base;      // 温度基准
    uint16_t current_base;   // 电流基准
    float    voltage;
    float    power;
};

// 按通道号顺序打印 8 路 DO/DI 状态（bit0 在最左），与控制配置对照
void print_io(int tcp_port, const modbus_mapping_t* mb) {
    char do_bits[9] = {};
    char di_bits[9] = {};
    for (int i = 0; i < 8; ++i) {
        do_bits[i] = mb->tab_bits[i] ? '1' : '0';
        di_bits[i] = mb->tab_input_bits[i] ? '1' : '0';
    }
    std::printf("[%d] DO=%s DI=%s\n", tcp_port, do_bits, di_bits);
}

void slave_main(SlaveSpec spec) {
    modbus_t* ctx = modbus_new_tcp("127.0.0.1", spec.tcp_port);
    if (ctx == nullptr) {
        std::printf("[%d] modbus_new_tcp failed\n", spec.tcp_port);
        return;
    }
    // nb_bits=200(线圈 DO), nb_input_bits=200(离散输入 DI), nb_registers=400, nb_input_registers=0
    modbus_mapping_t* mb = modbus_mapping_new(200, 200, 400, 0);
    if (mb == nullptr) {
        std::printf("[%d] modbus_mapping_new failed\n", spec.tcp_port);
        modbus_free(ctx);
        return;
    }

    set_float_cdab(&mb->tab_registers[2], spec.voltage);   // 电压
    mb->tab_registers[4] = 0x0001;                         // 电能 123456
    mb->tab_registers[5] = 0xE240;
    set_float_abcd(&mb->tab_registers[100], spec.power);   // 功率
    mb->tab_registers[201] = 0x0012;                       // 电能 BCD 123456
    mb->tab_registers[202] = 0x3456;

    int listen_fd = modbus_tcp_listen(ctx, 1);
    if (listen_fd == -1) {
        std::printf("[%d] listen failed: %s\n", spec.tcp_port, modbus_strerror(errno));
        modbus_mapping_free(mb);
        modbus_free(ctx);
        return;
    }
    std::printf("[%d] listening\n", spec.tcp_port);
    std::fflush(stdout);

    uint8_t query[MODBUS_TCP_MAX_ADU_LENGTH];
    for (;;) {
        if (modbus_tcp_accept(ctx, &listen_fd) == -1) {
            std::printf("[%d] accept failed: %s\n", spec.tcp_port, modbus_strerror(errno));
            break;
        }
        std::printf("[%d] client connected\n", spec.tcp_port);
        std::fflush(stdout);

        int n = 0;
        for (;;) {
            const int rc = modbus_receive(ctx, query);
            if (rc == -1) {
                std::printf("[%d] client disconnected\n", spec.tcp_port);
                std::fflush(stdout);
                break;
            }
            if (rc > 0) {
                const uint8_t fc = (rc > 7) ? query[7] : 0;  // MBAP 头 7 字节后是功能码
                const uint8_t slave = (rc > 6) ? query[6] : 0;  // MBAP 第 7 字节是从站地址
                mb->tab_registers[0] = static_cast<uint16_t>((spec.status_base + n) & 0x7);
                mb->tab_registers[1] = static_cast<uint16_t>(spec.temp_base + n % 10);
                mb->tab_registers[6] = static_cast<uint16_t>(spec.current_base + n % 5);
                if (slave == 5) {
                    // demo 配置的 pdu1：100 起 电压/电流/功率 三个 CDAB float
                    const int phase = (n / 10) % 3;
                    const float voltage = phase == 1 ? 282.0f : (phase == 2 ? 150.0f : 230.5f);
                    set_float_cdab(&mb->tab_registers[100], voltage);
                    set_float_cdab(&mb->tab_registers[102], 12.5f);
                    set_float_cdab(&mb->tab_registers[104], spec.power);
                } else {
                    // local 配置：slave 1 的功率为 ABCD float
                    set_float_abcd(&mb->tab_registers[100], spec.power);
                }
                if (modbus_reply(ctx, query, rc, mb) == -1) {
                    std::printf("[%d] reply failed: %s\n", spec.tcp_port, modbus_strerror(errno));
                    break;
                }
                // DI 跟随 DO，模拟执行器状态反馈
                for (int i = 0; i < 8; ++i) {
                    mb->tab_input_bits[i] = mb->tab_bits[i];
                }
                // 控制写入时打印模拟器侧的测试数据
                if (fc == 0x05) {  // 写单线圈
                    const int coil = (query[8] << 8) | query[9];
                    const int on = (query[10] << 8) | query[11];
                    std::printf("[%d] DO write: coil %d -> %d\n", spec.tcp_port, coil, on ? 1 : 0);
                    print_io(spec.tcp_port, mb);
                    std::fflush(stdout);
                } else if (fc == 0x0F) {  // 写多线圈
                    const int start = (query[8] << 8) | query[9];
                    const int count = (query[10] << 8) | query[11];
                    std::printf("[%d] DO write: coils %d..%d ->", spec.tcp_port,
                                start, start + count - 1);
                    for (int i = 0; i < count; ++i) {
                        std::printf(" %d", (query[13 + i / 8] >> (i % 8)) & 1);
                    }
                    std::printf("\n");
                    print_io(spec.tcp_port, mb);
                    std::fflush(stdout);
                }
                ++n;
            }
        }
    }

    modbus_mapping_free(mb);
    modbus_close(ctx);
    modbus_free(ctx);
}

} // namespace

int main() {
    const SlaveSpec slaves[] = {
        {1502, 0, 25, 10, 230.5f, 12.34f},
        {1503, 1, 35, 20, 380.0f, 45.67f},
    };

    std::thread t1(slave_main, slaves[0]);
    std::thread t2(slave_main, slaves[1]);
    t1.join();
    t2.join();
    return 0;
}
