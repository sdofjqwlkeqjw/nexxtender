#include <cassert>
#include <cstdio>
#include <string>
#define ESP_LOGD(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
std::string format_hex_pretty(uint8_t *, size_t) { return {}; }
#include "../config/nexxtender_packages/nexxtender.h"

int main() {
    std::string bytes("\x80\xff\x00\x80", 4);
    assert(getSignedInt(bytes, 0) == -2147418240);
    assert(getShort(bytes, 0) == -128);
    assert(getInt(bytes, 1) == 0);
    assert(crc16("123456789", 9) == 0x4B37);
    assert(!check_crc("", 0) && !check_crc("a", 1));
    std::string map(1, char(0xb2));
    for (int i = 2; i < 20; ++i) {
        map.push_back(i);
        map.append("\x19\x01\xff", 3);
    }
    ChargerField fields[18];
    for (size_t i = 0; i <= map.size(); ++i) {
        auto frame = map.substr(0, i) + "xx";
        add_crc_to_data(frame, frame.size());
        assert(decode_config(frame, fields) == (i == map.size()));
    }
    assert(fields[17].key == 19 && fields[17].value == 511);
}
