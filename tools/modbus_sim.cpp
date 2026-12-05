// 本地调试用的 Modbus TCP 从站：127.0.0.1:1502，slave 1。
// 保持寄存器每收到一次请求就变化一点，便于观察采集值刷新。
#include <cstdint>
#include <cstdio>
#include <cstring>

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

} // namespace

int main() {
    modbus_t* ctx = modbus_new_tcp("127.0.0.1", 1502);
    if (ctx == nullptr) {
        std::printf("modbus_new_tcp failed\n");
        return 1;
    }
    modbus_mapping_t* mb = modbus_mapping_new(0, 0, 200, 0);
    if (mb == nullptr) {
        std::printf("modbus_mapping_new failed\n");
        modbus_free(ctx);
        return 1;
    }

    set_float_cdab(&mb->tab_registers[2], 230.5f);   // 电压
    mb->tab_registers[4] = 0x0001;                   // 电能 123456
    mb->tab_registers[5] = 0xE240;
    set_float_abcd(&mb->tab_registers[100], 12.34f); // 功率

    int listen_fd = modbus_tcp_listen(ctx, 1);
    if (listen_fd == -1) {
        std::printf("listen failed: %s\n", modbus_strerror(errno));
        return 1;
    }
    std::printf("modbus_sim listening 127.0.0.1:1502, slave 1\n");
    std::fflush(stdout);

    if (modbus_tcp_accept(ctx, &listen_fd) == -1) {
        std::printf("accept failed: %s\n", modbus_strerror(errno));
        return 1;
    }
    std::printf("client connected\n");
    std::fflush(stdout);

    uint8_t query[MODBUS_TCP_MAX_ADU_LENGTH];
    int n = 0;
    for (;;) {
        const int rc = modbus_receive(ctx, query);
        if (rc == -1) {
            std::printf("client disconnected\n");
            break;
        }
        if (rc > 0) {
            mb->tab_registers[0] = static_cast<uint16_t>(n & 0x7);       // 状态位
            mb->tab_registers[1] = static_cast<uint16_t>(25 + n % 10);   // 温度
            mb->tab_registers[6] = static_cast<uint16_t>(10 + n % 5);    // 电流
            modbus_reply(ctx, query, rc, mb);
            ++n;
        }
    }

    modbus_mapping_free(mb);
    modbus_close(ctx);
    modbus_free(ctx);
    return 0;
}
