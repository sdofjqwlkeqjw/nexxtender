#ifndef NEXXTENDER_UTILS_H
#define NEXXTENDER_UTILS_H

#include <cstdint>
#include <string>

// Skip duplicate notifications without suppressing scheduled template refreshes.
template<class Entity, class Value>
inline void publish_if_changed(Entity *entity, const Value &value) {
    if (!entity->has_state() || entity->state != value)
        entity->publish_state(value);
}

// All times are ESP uptime, independent of charger clock and SNTP.
struct ChargerFeed {
    // Cache only the CCCD handle, never pointers into the released GATT cache.
    uint16_t notify_descriptor = 0;
    uint32_t last = 0, count = 0;
    bool seen = false, expired = false, day_old = false;
    void reset() { *this = ChargerFeed{}; }
    void received(uint32_t now) {
        last = now;
        expired = day_old = false;
        seen = true;
        ++count;
    }
    // A stale feed must stay stale across millis() wrap, even after 49.7 days.
    bool fresh(uint32_t now, uint32_t limit) const {
        return seen && !expired && now - last < limit;
    }
    int age_seconds(uint32_t now) const {
        if (!seen) return -1;
        if (day_old || now - last >= 86400000U) return 86400;
        return int((now - last) / 1000U);
    }
    bool expire(uint32_t now, bool force) {
        if (seen && now - last >= 86400000U) day_old = true;
        if (!seen || expired || (!force && now - last < 45000U)) return false;
        expired = true;
        return true;
    }
};
// One recovery reboot per outage. A new boot starts disarmed and must
// receive fresh grid data after ten minutes online to arm the next one.
struct BleRecovery {
    enum Action { NONE, SCAN, RESET_CLIENT, REBOOT, ABORT };
    uint32_t since = 0, last_scan = 0, last_reset = 0, busy_since = 0;
    uint32_t drops = 0, attempts = 0;
    bool armed = false, busy = false, aborting = false;
    void transition(uint32_t now) {
        since = last_scan = last_reset = now;
        busy = aborting = false;
    }
    Action tick(uint32_t now, bool enabled, bool online, bool fresh, bool pending) {
        if (!enabled) {
            transition(now);
            armed = false;
            return NONE;
        }
        if (online && !aborting) {
            if (fresh && now - since >= 600000U) armed = true;
            if (pending && !busy) busy_since = now;
            busy = pending;
            if (busy && now - busy_since >= 120000U) {
                transition(now);
                aborting = true;
                return ABORT;
            }
            return NONE;
        }
        if (armed && now - since >= 600000U) {
            armed = false;
            return REBOOT;
        }
        if (now - last_reset >= 180000U) {
            last_scan = last_reset = now;
            ++attempts;
            return RESET_CLIENT;
        }
        if (now - last_scan >= 60000U) {
            last_scan = now;
            ++attempts;
            return SCAN;
        }
        return NONE;
    }
};
inline BleRecovery &ble_recovery() { static BleRecovery recovery; return recovery; }

struct ChargerMonitor {
    ChargerFeed basic, grid, car, advanced;
    uint32_t since = 0, recovery = 0;
    enum Repair { HEALTHY, BASIC, GRID, CAR, ADVANCED, RECONNECT };
    Repair probing = HEALTHY;
    uint32_t probe_start = 0;
    bool cooling = false;
    uint8_t info_index = 0;
    uint32_t last_power_poll = 0, last_rssi_poll = 0, last_basic_poll = 0;
    uint32_t last_basic_probe = 0;
    static bool due(uint32_t now, uint32_t &last, uint32_t interval) {
        if (now - last < interval) return false;
        last = now;
        return true;
    }
    void connected(uint32_t now) {
        probing = HEALTHY;
        info_index = 0;
        since = last_power_poll = now;  // discovery already requests power
        last_rssi_poll = now - 300000U;
        last_basic_poll = now - 30000U;
        last_basic_probe = now - 60000U;
        basic.reset(); grid.reset(); car.reset(); advanced.reset();
    }
    // ISO text preserves seconds. A float epoch would round to ~2 minutes.
    template<class Entity, class Clock>
    void report_last_frame(Entity *sensor, uint32_t now, Clock clock) const {
        if (!clock.is_valid()) return;
        uint32_t age = UINT32_MAX;
        for (auto *feed : {&basic, &grid, &car, &advanced})
            if (feed->seen && !feed->day_old && now - feed->last < age) age = now - feed->last;
        if (age == UINT32_MAX) return;
        auto local = Clock::from_epoch_local(clock.timestamp - age / 1000);
        publish_if_changed(sensor, local.strftime("%Y-%m-%d %H:%M:%S"));
    }
    // Refresh one notification subscription or retry the advanced read.
    // Only a valid feed packet can clear its stale state.
    Repair repair(uint32_t now, bool charging) {
        if (cooling && now - recovery >= 300000U) cooling = false;
        if (now - since < 45000U) return HEALTHY;
        auto missing = [&](Repair stream) {
            switch (stream) {
                case BASIC: return !basic.fresh(now, 45000U);
                case GRID: return !grid.fresh(now, 45000U);
                case CAR: return charging && !car.fresh(now, 45000U);
                case ADVANCED: return !advanced.fresh(now, 45000U);
                default: return false;
            }
        };
        // Never-seen Basic alone must not tear down live grid/power telemetry.
        // Retry periodically, but retain reconnect escalation if other feeds fail
        // or a previously working Basic feed goes stale.
        const bool isolated_basic = !basic.seen && grid.fresh(now, 45000U) && advanced.fresh(now, 45000U);
        if (probing == BASIC && isolated_basic && now - probe_start >= 15000U)
            probing = HEALTHY;
        if (probing != HEALTHY && missing(probing)) {
            if (now - probe_start < 15000U || cooling) return HEALTHY;
            recovery = now;
            cooling = true;
            probing = HEALTHY;
            return RECONNECT;
        }
        probing = HEALTHY;
        for (auto stream : {BASIC, GRID, ADVANCED, CAR}) {
            if (missing(stream)) {
                if (stream == BASIC && isolated_basic && now - last_basic_probe < 60000U) continue;
                if (stream == BASIC) last_basic_probe = now;
                probing = stream;
                probe_start = now;
                return stream;
            }
        }
        return HEALTHY;
    }
};
inline ChargerMonitor &charger_monitor() {
    static ChargerMonitor monitor;
    return monitor;
}

inline uint8_t getByte(const std::string &x, size_t i) {
    return i < x.size() ? static_cast<uint8_t>(x[i]) : 0;
}

// Observed on Nexxtender Home FW 3.65.0 after a physical unplug.
// A zero pilot by itself is not evidence that the vehicle is disconnected.
inline bool zero_pilot_stopped_packet(const std::string &x) {
    if (x.size() != 14 || getByte(x, 2) != 3) return false;
    for (size_t i = 0; i < x.size(); ++i)
        if (i != 2 && getByte(x, i) != 0) return false;
    return true;
}

inline bool zero_pilot_idle(uint32_t now, float l1, float l2, float l3, float power) {
    const auto &m = charger_monitor();
    return m.basic.fresh(now, 10000U) && m.car.fresh(now, 15000U) && m.advanced.fresh(now, 30000U) &&
           l1 == 0.0f && l2 == 0.0f && l3 == 0.0f && power == 0.0f;
}

inline uint16_t getUShort(const std::string &x, size_t i) {
    if (i >= x.size() || x.size() - i < 2) return 0;
    return getByte(x, i) | (getByte(x, i + 1) << 8);
}

inline uint32_t getInt(const std::string &x, size_t i) {
    if (i >= x.size() || x.size() - i < 4) return 0;
    return getUShort(x, i) | (uint32_t(getUShort(x, i + 2)) << 16);
}

// Only accept a four-byte UTC value received during this GET. The payload
// and POPPED may arrive in either order. Never reuse cached config bytes.
struct ChargerClockRead {
    bool popped = false;
    uint32_t epoch = 0;
    void reset() { popped = false; epoch = 0; }
    void data(const std::string &x) {
        if (x.size() == 4) epoch = getInt(x, 0);
    }
    bool complete() const { return popped && epoch != 0; }
    bool agrees(int64_t now) const {
        const int64_t delta = int64_t(epoch) - now;
        return complete() && delta >= -5 && delta <= 5;
    }
};
inline ChargerClockRead &charger_clock_read() {
    static ChargerClockRead pending;
    return pending;
}

inline int32_t getSignedInt(const std::string &x, size_t i) {
    return static_cast<int32_t>(getInt(x, i));
}

inline int16_t getShort(const std::string &x, size_t i) {
    return static_cast<int16_t>(getUShort(x, i));
}

inline int8_t getInt8(const std::string &x, size_t i) {
    return static_cast<int8_t>(getByte(x, i));
}

uint16_t crc16(const std::string &data, size_t length) {
    if (length > data.size()) return 0;
    uint16_t crc = 0xFFFF;
    const uint16_t polynomial = 0xA001;

    for (size_t i = 0; i < length; ++i) {
        crc ^= getByte(data, i);
        for (size_t j = 0; j < 8; ++j) {
            if ((crc & 0x0001) != 0) {
                crc = (crc >> 1) ^ polynomial;
            } else {
                crc >>= 1;
            }
        }
    }
    return crc;
}

void add_crc_to_data(std::string& data, size_t length) {
    if (length < 2 || length > data.size()) return;
    // Calculate CRC for the original data excluding the last two bytes
    uint16_t crc = crc16(data, length - 2);

    // Add the CRC to the end of the data array
    data[length - 2] = crc & 0xFF;           // LSB of CRC
    data[length - 1] = (crc >> 8) & 0xFF;    // MSB of CRC
}

bool check_crc(const std::string& data, size_t length) {
    if (length < 2 || length > data.size()) return false;
    // Calculate CRC for the original data excluding the last two bytes
    uint16_t calculated_crc = crc16(data, length - 2);

    // Extract the CRC bytes from the data array
    uint16_t received_crc = getUShort(data, length - 2);

    ESP_LOGD("check_crc", "Checksum Check: received: %d, calculated: %d", received_crc, calculated_crc);

    // Compare the calculated CRC with the received CRC
    return calculated_crc == received_crc;
}

// The charger embeds a B2 map (18 scalar entries) before the CRC.
struct ChargerField {
    uint8_t key;
    uint32_t value;
    size_t offset;
    size_t width;
};

inline bool decode_config(const std::string &data, ChargerField (&fields)[18]) {
    if (!check_crc(data, data.size())) return false;
    const size_t end = data.size() - 2;
    size_t pos = data.find(static_cast<char>(0xB2));
    if (pos >= end) return false;
    ++pos;
    uint32_t seen = 0;
    for (auto &field : fields) {
        if (end - pos < 2) return false;
        field.key = getByte(data, pos++);
        if (field.key >= 24 || (seen & (1u << field.key))) return false;
        seen |= 1u << field.key;
        field.offset = pos;
        const auto tag = getByte(data, pos++);
        if (tag < 24) {
            field.value = tag;
        } else if (tag <= 26) {
            const size_t count = 1u << (tag - 24);
            if (end - pos < count) return false;
            field.value = 0;
            for (size_t i = 0; i < count; ++i)
                field.value = (field.value << 8) | getByte(data, pos++);
        } else if ((tag == 0xf4 || tag == 0xf5) && field.key != 19) {
            field.value = tag == 0xf5;
        } else {
            return false;
        }
        field.width = pos - field.offset;
    }
    return true;
}

inline const char *grid_name(uint64_t code) {
    return code < 2 ? "Mono/Tri+N" : code < 4 ? "Tri" : "unknown";
}

// Only the last byte of a small unsigned integer needs changing, even
// when the charger uses a wider CBOR encoding.
inline int grid_code(const std::string &frame, bool cbor, size_t &offset) {
    if (!cbor) {
        if (frame.size() != 15 || !check_crc(frame, frame.size())) return -1;
        offset = 4;
        return getByte(frame, offset);
    }
    ChargerField fields[18];
    if (!decode_config(frame, fields)) return -1;
    for (const auto &field : fields) {
        if (field.key != 9 || getByte(frame, field.offset) >= 0xf4) continue;
        offset = field.offset + field.width - 1;
        return field.value <= 3 ? int(field.value) : -1;
    }
    return -1;
}

// The current slider and grid selector share the same exclusive BLE handshake.
// Never construct a current write from cached slider values.
inline int current_limit(const std::string &frame, bool cbor, ChargerField &limit) {
    if (!cbor) {
        if (frame.size() != 15 || !check_crc(frame, frame.size())) return -1;
        limit = {5, getByte(frame, 1), 1, 1};
    } else {
        ChargerField fields[18];
        if (!decode_config(frame, fields)) return -1;
        limit = {};
        for (const auto &field : fields)
            if (field.key == 5) limit = field;
        if (!limit.width || getByte(frame, limit.offset) >= 0xf4) return -1;
    }
    return limit.value >= 6 && limit.value <= 32 ? int(limit.value) : -1;
}

struct ConfigChange {
    // Protocol support survives cache invalidation after a write.
    bool has_cbor = false;
    bool current = false;
    std::string sent;
    int amps() const {
        ChargerField field;
        return current_limit(frame, cbor, field);
    }
    bool confirmed_current() const {
        return current && matches() && frame == sent;
    }
    bool prepare_current() {
        ChargerField field;
        if (target < 6 || target > 32 || current_limit(frame, cbor, field) < 0) return false;
        // CBOR values >= 24 require a separate argument byte. Preserve
        // existing wider encodings and every unrelated byte.
        if (cbor && field.width == 1 && target >= 24) {
            frame.replace(field.offset, 1, {char(0x18), char(target)});
        } else {
            frame[field.offset + field.width - 1] = char(target);
        }
        add_crc_to_data(frame, frame.size());
        return amps() == target;
    }

    bool unplugged = false;
    bool zero_pilot_unplugged = false;
    bool cbor = false;
    int target = -1;
    int expected = 0;
    std::string frame;

    // Status and payload are separate BLE notifications. Accept either order
    // but never use a payload from the previous request as the readback.
    bool read_ack = false;
    void begin_read() {
        frame.clear();
        read_ack = false;
        expected = read_reply();
    }
    void on_status(int value) {
        if (!active() || value != expected) return;
        if (value == read_reply()) {
            read_ack = true;
            if (frame.empty()) return;
        }
        expected = 0;
    }
    void on_data(const std::string &data) {
        if (!active() || expected != read_reply() || data.empty()) return;
        frame = data;
        if (read_ack) expected = 0;
    }
    bool active() const { return target >= 0; }
    void finish() { target = -1; expected = 0; frame.clear(); current = false; sent.clear(); }
    int read_reply() const { return cbor ? 0x5006 : 0x5003; }
    int code() const {
        size_t pos;
        return grid_code(frame, cbor, pos);
    }
    bool matches() const {
        if (current) return active() && amps() == target;
        const int raw = code();
        return active() && raw >= 0 && raw <= 3 && raw / 2 == target / 2;
    }
    bool prepare() {
        if (current) return prepare_current();
        size_t pos;
        const int raw = grid_code(frame, cbor, pos);
        if (!unplugged || (target != 0 && target != 3) || raw < 0 || raw > 3) return false;
        frame[pos] = char(target);
        add_crc_to_data(frame, frame.size());
        return true;
    }
};

inline ConfigChange &config_change() {
    static ConfigChange change;
    return change;
}

// Display only. Keep the charger payload intact, including all-day ranges.
inline int schedule_minute(uint64_t raw) { return raw < 1440 ? int(raw) : -1; }
inline std::string schedule_text(int start, int end, int offset) {
    if (start < 0 || start >= 1440 || end < 0 || end >= 1440) return "unknown";
    if (start == 0 && end == 1439) return "0h00 - 23h59";
    auto local = [offset](int m) { return (m + offset % 1440 + 1440) % 1440; };
    const int a = local(start), b = local(end);
    char out[20];
    std::snprintf(out, sizeof(out), "%dh%02d - %dh%02d", a/60, a%60, b/60, b%60);
    return out;
}

void logd_x(const char* device_name, const std::string &x) {
    ESP_LOGD(device_name, "%s", format_hex_pretty((const uint8_t *) x.data(), x.size()).c_str());
}

void logd_s(const char* device_name, const std::string &x) {
    ESP_LOGD(device_name, "%s", x.c_str());
}

int convert_time_string_to_minutes(const std::string &time_str) {
    // Parse the input string
    int hours, minutes;
    if (sscanf(time_str.c_str(), "%2dh%2d", &hours, &minutes) != 2) {
        ESP_LOGE("convert_time_string_to_minutes", "Invalid time format: %s", time_str.c_str());
        return -1; // Return an error value
    }

    // Verify hours and minutes are within valid range
    if (hours < 0 || hours > 23 || minutes < 0 || minutes > 59) {
        ESP_LOGE("convert_time_string_to_minutes", "Invalid time range: %02d:%02d", hours, minutes);
        return -1; // Return an error value
    }

    // Calculate total minutes
    int total_minutes = hours * 60 + minutes;
    return total_minutes;
}

// Function to check if daylight saving time (DST) is in effect
bool is_dst(int timestamp_utc) {
    // DST starts on the last Sunday of March and ends on the last Sunday of October
    // Determine the year of the timestamp
    int year = timestamp_utc / (365 * 24 * 60); // Assuming a non-leap year
    // Calculate the last Sunday in March
    int last_sunday_march = 31 - ((5 * year / 4 + 4) % 7); // Daylight saving time starts
    // Calculate the last Sunday in October
    int last_sunday_october = 31 - ((5 * (year + 1) / 4 + 1) % 7); // Daylight saving time ends
    // Check if the timestamp falls within the DST period
    return (timestamp_utc >= last_sunday_march * 24 * 60 && timestamp_utc < last_sunday_october * 24 * 60);
}

#endif
