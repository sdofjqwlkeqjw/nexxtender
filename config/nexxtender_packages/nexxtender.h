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
    uint32_t last = 0;
    uint32_t count = 0;
    bool seen = false;
    void reset() { seen = false; count = 0; }
    void received(uint32_t now) { last = now; seen = true; ++count; }
    bool fresh(uint32_t now, uint32_t limit) const { return seen && now - last < limit; }
};
struct ChargerMonitor {
    ChargerFeed basic, grid, car, advanced;
    uint32_t since = 0, recovery = 0;
    bool cooling = false;
    void connected(uint32_t now) {
        since = now;
        basic.reset(); grid.reset(); car.reset(); advanced.reset();
    }
    bool recover(uint32_t now, bool charging) {
        if (cooling && now - recovery < 300000U) return false;
        cooling = false;
        if (now - since < 60000U) return false;
        // An idle car may be silent. Require both notification streams to
        // stall at idle, or loss of the grid feed during active charging.
        if (grid.fresh(now, 60000U) || (!charging && basic.fresh(now, 60000U))) return false;
        recovery = now;
        cooling = true;
        return true;
    }
};
inline ChargerMonitor &charger_monitor() {
    static ChargerMonitor monitor;
    return monitor;
}

inline uint8_t getByte(const std::string &x, size_t i) {
    return i < x.size() ? static_cast<uint8_t>(x[i]) : 0;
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

std::string getTimeString(int minutes) {
    char time_string[20];
    minutes += 60; // add 1 hour due to timezone
    int hours = minutes / 60;
    int remaining_minutes = minutes % 60;
    std::snprintf(time_string, sizeof(time_string), "%dh%02d", hours, remaining_minutes);
    return std::string(time_string);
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
