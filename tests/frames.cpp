#include <cstdint>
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
    assert(schedule_text(0, 1439, 60) == "0h00 - 23h59");
    assert(schedule_text(0, 1439, 120) == "0h00 - 23h59");
    assert(schedule_text(1320, 420, 60) == "23h00 - 8h00");
    assert(schedule_text(1320, 420, 120) == "0h00 - 9h00");
    assert(schedule_text(120, 1439, 60) == "3h00 - 0h59");
    assert(schedule_text(5, 65, -60) == "23h05 - 0h05");
    assert(schedule_minute(1440) == -1 && schedule_minute(UINT64_MAX) == -1);
    assert(schedule_text(-1, 0, 0) == "unknown");

    using R = BleRecovery;
    R r;
    auto offline = [&](uint32_t t) { return r.tick(t, true, false, false, false); };
    assert(offline(59999) == R::NONE);
    assert(offline(60000) == R::SCAN);
    assert(offline(180000) == R::RESET_CLIENT);
    assert(offline(600000) == R::RESET_CLIENT);  // never connected: no restart loop
    r.transition(610000);
    assert(r.tick(1210000, true, true, true, false) == R::NONE && r.armed);
    r.transition(1220000);
    assert(offline(1820000) == R::REBOOT);
    assert(offline(2420000) != R::REBOOT);
    r.transition(0);
    assert(r.tick(0, true, true, false, true) == R::NONE);
    assert(r.tick(119999, true, true, false, true) == R::NONE);
    assert(r.tick(120000, true, true, false, true) == R::ABORT);
    assert(r.tick(300000, true, true, false, true) == R::RESET_CLIENT);
    r.transition(300001);
    assert(r.tick(1000000, true, true, true, false) == R::NONE && r.armed);
    assert(r.tick(2000000, false, false, false, false) == R::NONE && !r.armed);
    r.transition(UINT32_MAX-100);
    assert(offline(59898) == R::NONE);
    assert(offline(59899) == R::SCAN);

    ChargerClockRead clock;
    const std::string epoch("\x00\x00\x00\x68", 4);
    constexpr int64_t now = 0x68000000;
    clock.data(epoch);
    assert(!clock.complete());
    clock.popped = true;
    assert(clock.complete() && clock.agrees(now));
    assert(clock.agrees(now + 5) && clock.agrees(now - 5));
    assert(!clock.agrees(now + 6) && !clock.agrees(now - 6));
    clock.reset();
    clock.popped = true;
    clock.data(std::string(15, 'a'));  // old configuration
    clock.data(epoch.substr(1));
    clock.data(std::string(4, 0));
    assert(!clock.complete());
    clock.data(epoch);
    assert(clock.agrees(now));
    clock.reset();
    assert(!clock.complete() && !clock.popped && clock.epoch == 0);

    struct TestClock {
        int timestamp;
        bool is_valid() const { return timestamp > 0; }
        static TestClock from_epoch_local(int t) { return {t}; }
        std::string strftime(const char *) { return std::to_string(timestamp); }
    };
    Entity<std::string> stamp;
    ChargerMonitor frames;
    frames.report_last_frame(&stamp, 4000, TestClock{100});
    assert(!stamp.has_state());
    frames.basic.received(500);
    frames.car.received(2000);
    frames.report_last_frame(&stamp, 4000, TestClock{0});
    assert(!stamp.has_state());
    frames.report_last_frame(&stamp, 4000, TestClock{100});
    assert(stamp.state == "98");

    ChargerFeed stream;
    assert(!stream.expire(100000, true));
    stream.received(5000);
    assert(!stream.expire(49999, false));
    assert(stream.expire(50000, false));
    assert(!stream.expire(50001, false) && !stream.expire(50001, true));
    assert(!stream.fresh(50001, 60000));  // expiry is latched until the next packet
    stream.received(50002);
    assert(stream.expire(50003, true));
    stream.reset();
    assert(!stream.expire(60000, true));
    stream.received(UINT32_MAX - 100);
    assert(!stream.expire(44898, false) && stream.expire(44899, false));

    ChargerMonitor polls;
    polls.connected(UINT32_MAX - 100);
    assert(polls.due(0, polls.last_rssi_poll, 300000));
    assert(!polls.due(14898, polls.last_power_poll, 15000));
    assert(polls.due(14899, polls.last_power_poll, 15000));
    assert(!polls.due(14900, polls.last_power_poll, 15000));
    assert(!polls.due(299999, polls.last_rssi_poll, 300000));
    assert(polls.due(300000, polls.last_rssi_poll, 300000));
    polls.info_index = 4;
    polls.connected(350000);
    assert(polls.info_index == 0 && !polls.due(350000, polls.last_power_poll, 15000));

    ChargerMonitor m;
    m.connected(0);
    using M = ChargerMonitor;
    assert(m.repair(44999, true) == M::HEALTHY);
    assert(m.repair(45000, true) == M::BASIC);
    m.basic.received(46000);
    assert(m.repair(50000, true) == M::GRID);
    assert(m.repair(64999, true) == M::HEALTHY);
    assert(m.repair(65000, true) == M::RECONNECT);
    m.grid.notify_descriptor = 42;
    m.connected(66000);
    assert(m.grid.notify_descriptor == 0);
    assert(!m.basic.seen && m.probing == M::HEALTHY);
    assert(m.repair(111000, false) == M::BASIC);
    assert(m.repair(364999, false) == M::HEALTHY);
    assert(m.repair(365000, false) == M::RECONNECT);
    m.connected(370000);
    m.basic.received(659999);
    m.advanced.received(659999);
    m.grid.received(659999);
    assert(m.repair(660000, false) == M::HEALTHY);
    assert(m.repair(660000, true) == M::CAR);
    m.car.received(660001);
    assert(m.repair(680000, true) == M::HEALTHY);
    ChargerFeed stale;
    assert(stale.age_seconds(1000) == -1);
    stale.received(1000);
    assert(stale.expire(46000, false));
    assert(!stale.expire(86401000U, false));
    assert(!stale.fresh(1001, 45000U) && stale.age_seconds(1001) == 86400);
    stale.received(1002);
    assert(stale.fresh(1003, 45000U) && stale.age_seconds(1003) == 0);
    m.grid.received(UINT32_MAX - 100);
    assert(m.grid.fresh(200, 302));
    assert(!m.grid.fresh(200, 301));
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

    // Reproduce 23 -> 32 A, including the CBOR one-byte boundary.
    for (bool cbor : {false, true}) {
        ConfigChange c;
        c.current = true;
        c.cbor = c.has_cbor = cbor;
        c.target = 32;
        if (cbor) {
            c.frame = char(0xb2);
            for (int key = 1; key <= 19; ++key) {
                if (key == 11) continue;
                c.frame.push_back(char(key));
                c.frame.push_back(char(key == 5 ? 23 : key == 19 ? 13 : 0));
            }
            c.frame += "xx";
        } else {
            c.frame = std::string(15, 0);
            c.frame[0] = 50;
            c.frame[1] = 23;
            c.frame[3] = 6;
        }
        add_crc_to_data(c.frame, c.frame.size());
        const auto before = c.frame;
        assert(c.amps() == 23 && !c.matches());
        assert(c.prepare() && c.matches() && c.amps() == 32);
        auto expected = before;
        if (cbor) expected.replace(10, 1, "\x18\x20", 2);
        else expected[1] = 32;
        add_crc_to_data(expected, expected.size());
        assert(c.frame == expected);
        c.sent = c.frame;
        c.begin_read();
        c.on_status(c.read_reply());
        assert(c.expected != 0 && !c.confirmed_current());
        c.on_data(expected);
        assert(c.expected == 0 && c.confirmed_current());
        c.begin_read();
        c.on_data(expected);
        c.on_status(cbor ? 0x5005 : 0x5002);  // late write acknowledgement
        assert(c.expected == c.read_reply());
        c.on_status(c.read_reply());
        assert(c.expected == 0 && c.confirmed_current());
        c.on_data(before);
        assert(c.confirmed_current());
        c.frame = before;
        assert(!c.confirmed_current());
        c.frame = expected;
        assert(c.confirmed_current());
        c.frame[2] ^= 1;  // charge mode changed despite the correct current
        add_crc_to_data(c.frame, c.frame.size());
        assert(c.matches() && !c.confirmed_current());
        c.frame = expected;
        c.target = 6;
        assert(c.prepare() && c.amps() == 6);
        for (int invalid : {5, 33}) {
            c.target = invalid;
            assert(!c.prepare());
        }
        c.target = 23;
        c.frame.back() ^= 1;
        assert(!c.prepare());
        if (cbor) {
            c.frame = before;
            c.frame[10] = char(0xf5);
            add_crc_to_data(c.frame, c.frame.size());
            assert(!c.prepare());
        }
        c.finish();
        assert(!c.active() && !c.current && c.sent.empty() && c.has_cbor == cbor);
    }

    for (bool cbor : {false, true}) {
        ConfigChange g;
        g.cbor = cbor;
        g.frame = cbor ? map + "xx" : std::string(15, 'a');
        const size_t pos = cbor ? fields[7].offset + 2 : 4;
        if (cbor) g.frame[pos - 1] = 0;
        for (int code = 0; code <= 4; ++code) {
            g.frame[pos] = char(code);
            add_crc_to_data(g.frame, g.frame.size());
            const auto before = g.frame;
            g.target = code < 2 ? 3 : 0;
            g.unplugged = false;
            assert(!g.prepare() && before == g.frame);
            g.unplugged = true;
            assert(!g.matches());
            assert(std::string(grid_name(g.code())) ==
                   (code < 2 ? "Mono/Tri+N" : code < 4 ? "Tri" : "unknown"));
            if (code == 4) {
                assert(!g.prepare() && before == g.frame);
                continue;
            }
            assert(g.prepare() && g.matches());
            assert(g.code() == g.target);
            for (size_t j = 0; j < before.size() - 2; ++j)
                if (j != pos) assert(before[j] == g.frame[j]);
            g.frame.back() ^= 1;
            assert(!g.matches() && !g.prepare());
            g.finish();
            g.frame = before;
            assert(!g.active() && !g.prepare());
        }
    }
}
