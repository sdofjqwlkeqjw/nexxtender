#include <cassert>
#include <cstdio>
#include <string>
#define ESP_LOGD(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
std::string format_hex_pretty(uint8_t *, size_t) { return {}; }
#include "../config/nexxtender_packages/nexxtender.h"

template<class T> struct Entity {
    T state{};
    int count = 0;
    bool has_state() const { return count != 0; }
    void publish_state(const T &next) { state = next; ++count; }
};

int main() {
    assert(getTimeString(0) == "1h00");
    assert(getTimeString(1379) == "23h59");
    assert(getTimeString(1380) == "0h00");
    assert(getTimeString(1439) == "0h59");
    assert(getTimeString(1440) == "1h00");
    assert(getTimeString(-1).empty() && getTimeString(1441).empty());
    assert(clock_matches(1797556224u, 1797556234));
    assert(clock_matches(1797556224u, 1797556214));
    assert(!clock_matches(1797556224u, 1797556235));
    assert(!clock_matches(0, 0));
    assert(!clock_matches(0xffffffffu, 1));
    Entity<float> phases;
    Entity<std::string> status;
    for (int i = 0; i < 3000; ++i) {
        publish_if_changed(&phases, 0);
        publish_if_changed(&status, std::string("Plugged"));
    }
    assert(phases.count == 1 && status.count == 1);
    publish_if_changed(&phases, 3);
    publish_if_changed(&status, std::string("Charging"));
    assert(phases.count == 2 && status.count == 2);
    // Scheduled updates deliberately bypass the notification filter.
    phases.publish_state(3);
    publish_if_changed(&phases, 3);
    assert(phases.count == 3);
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
