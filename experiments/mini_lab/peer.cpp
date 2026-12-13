#include "peer.h"
#include "mini_hid_probe.h"
#include "pairing.h"
#include "mini_ce80.h"
#include <atomic>

namespace {
constexpr uint16_t None = BLE_HS_CONN_HANDLE_NONE;
std::atomic<uint16_t> handle{None}, r1{0}, r2{0};
std::atomic<uint32_t> generation{0}, changes{0};
std::atomic<bool> subscribed{false}, overflow{false};
std::atomic<unsigned> r1Writes{0}, r2Writes{0}, r1Restores{0}, r2Restores{0};

// The host task only copies transient callback data. All discovery state,
// frame reassembly and button decisions belong to loop().
enum class Step { Hid, Services, Characteristics, Descriptors, Subscribe, Active, Error, Reconnect };
struct Event {
    uint32_t link;
    Step step;
    uint16_t status, start, end, uuid, size;
    uint8_t data[514];
};
QueueHandle_t events;
uint32_t current;
Step step = Step::Hid;
uint16_t serviceStart, serviceEnd, tx, rx, rxEnd, cccd;
uint32_t deadline;
const char* reason = "";
lab::Buttons buttons;
ucd2::Receiver receiver;
ucd2::Bytes writing;
size_t offset;
bool waiting, attempted;
unsigned notifications, heartbeats;

bool matches(const ble_uuid_any_t& uuid, uint16_t id) {
    if (uuid.u.type == BLE_UUID_TYPE_128) return NimBLEUUID(&uuid.u128) == NimBLEUUID(id);
    return ble_uuid_u16(&uuid.u) == id;
}

void post(const Event& e) {
    if (events && xQueueSend(events, &e, 0) != pdTRUE) overflow = true;
}

int gap(ble_gap_event* event, void*) {
    ce80::observe(*event);
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            lab_att::reset();
            r1Writes = r2Writes = r1Restores = r2Restores = 0;
            subscribed = false;
            ++generation;
            handle = event->connect.conn_handle;
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        handle = None;
        subscribed = false;
        ++generation;
        Serial.printf("[LAB] disconnected rc=%d\n", event->disconnect.reason);
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        Serial.printf("[LAB] encryption rc=%d\n", event->enc_change.status);
        break;
    case BLE_GAP_EVENT_SUBSCRIBE: {
        const auto& sub = event->subscribe;
        if (sub.conn_handle != handle || (sub.attr_handle != r1 && sub.attr_handle != r2)) break;
        const bool shutter = sub.attr_handle == r1;
        if (shutter) {
            subscribed = sub.cur_notify;
            ++changes;
        }
        if (sub.cur_notify && !sub.prev_notify) {
            if (sub.reason == BLE_GAP_SUBSCRIBE_REASON_WRITE) ++(shutter ? r1Writes : r2Writes);
            if (sub.reason == BLE_GAP_SUBSCRIBE_REASON_RESTORE) ++(shutter ? r1Restores : r2Restores);
        }
        Serial.printf("[LAB] %s notify=%u reason=%u\n", shutter ? "R1 shutter" : "R2 wake",
                      sub.cur_notify, sub.reason);
        break;
    }
    case BLE_GAP_EVENT_NOTIFY_RX: {
        const auto& in = event->notify_rx;
        if (in.conn_handle != handle || !in.om) break;
        Event e{generation, Step::Active, 0, in.attr_handle};
        e.size = OS_MBUF_PKTLEN(in.om);
        if (e.size && e.size <= sizeof(e.data) && !os_mbuf_copydata(in.om, 0, e.size, e.data)) post(e);
        break;
    }
    }
    return 0;
}

// The connection handle can be reused. Carry the generation into every callback.
uint32_t token(void* arg) { return reinterpret_cast<uintptr_t>(arg); }
void* context() { return reinterpret_cast<void*>(uintptr_t(current)); }

int service(uint16_t, const ble_gatt_error* error, const ble_gatt_svc* s, void* arg) {
    Event e{token(arg), Step::Services, error->status};
    if (s && !error->status) {
        char id[37];
        Serial.printf("[BE80] peer service %s %04X-%04X\n",
                      ble_uuid_to_str(&s->uuid.u, id), s->start_handle, s->end_handle);
        if (!matches(s->uuid, 0xBE80)) return 0;
        e.start = s->start_handle;
        e.end = s->end_handle;
    }
    post(e);
    return 0;
}

int characteristic(uint16_t, const ble_gatt_error* error, const ble_gatt_chr* c, void* arg) {
    Event e{token(arg), Step::Characteristics, error->status};
    if (c && !error->status) {
        e.start = c->def_handle;
        e.end = c->val_handle;
        if (matches(c->uuid, 0xBE81) && (c->properties & BLE_GATT_CHR_PROP_WRITE)) e.uuid = 0xBE81;
        if (matches(c->uuid, 0xBE82) && (c->properties & BLE_GATT_CHR_PROP_NOTIFY)) e.uuid = 0xBE82;
    }
    post(e);
    return 0;
}

int descriptor(uint16_t, const ble_gatt_error* error, uint16_t, const ble_gatt_dsc* d, void* arg) {
    Event e{token(arg), Step::Descriptors, error->status};
    if (d && !error->status) {
        if (!matches(d->uuid, 0x2902)) return 0;
        e.start = d->handle;
    }
    post(e);
    return 0;
}

int written(uint16_t, const ble_gatt_error* error, ble_gatt_attr*, void* arg) {
    post({token(arg), Step::Subscribe, error->status});
    return 0;
}

void fail(const char* message, int rc = 0) {
    Serial.printf("[BE80] step=%u %s rc=%d\n", unsigned(step), message, rc);
    step = Step::Error;
    reason = message;
    writing.clear();
    waiting = false;
}

// An application deadline does not cancel the outstanding ATT transaction.
// Retire this link. Only a new GAP session may re-enable either input path.
void closeProbe(const char* message) {
    const uint16_t conn = handle;
    const auto pending = step;
    step = Step::Reconnect;
    waiting = false;
    writing.clear();
    Serial.printf("[BE80] step=%u %s; dropping pending ATT, no retry\n", unsigned(pending), message);
    peer::printHandshake();
    if (!peer::connected()) return;
    const int rc = ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    Serial.printf("[BE80] disconnect requested rc=%d; Mini advertising resumes on disconnect\n", rc);
}

void check(int rc) {
    deadline = millis() + 8000;
    if (rc) fail("GATT error", rc);
}

void incoming(const Event& e) {
    if (e.start != rx) return;
    if (++notifications == 1) Serial.printf("[BE80] first BE82 RX bytes=%u\n", e.size);
    receiver.append({e.data, e.size});
    ucd2::Bytes frame;
    while (receiver.next(frame)) {
        if (frame[5] != ucd2::PlainHeaderSize) continue;
        ucd2::Message message;
        if (!ucd2::decodeMessage({frame.data() + frame[5], ucd2::readLE32(frame.data() + 8)}, message)) continue;
        if (frame[6] == 5 && message.code == 20601) {
            if (++heartbeats == 1) Serial.println("[BE80] first BE82 heartbeat 20601");
            continue;
        }
        if (frame[6] != 4 || step != Step::Active) continue;
        Serial.printf("[BE80] RX code=%u id=%lu\n", message.code, (unsigned long)message.id);
        buttons.receive(message, millis());
        if (buttons.ready()) Serial.printf("[BE80] %s %s\n", buttons.label(), buttons.result());
    }
}

void process(const Event& e) {
    const uint16_t conn = handle;
    if (e.link != current || !peer::connected()) return;
    if ((step == Step::Subscribe || step == Step::Active) && e.step == Step::Active) return incoming(e);
    if (e.step == Step::Subscribe && (step == Step::Subscribe || (step == Step::Active && waiting))) {
        if (e.status) return fail("Write failed", e.status);
        waiting = false;
        if (step == Step::Subscribe) {
            Serial.println("[BE80] BE82 subscribed; checking model");
            step = Step::Active;
            buttons.begin(millis());
        }
        return;
    }
    if (e.step != step) return;
    if (e.status && e.status != BLE_HS_EDONE) return fail("Discovery err", e.status);
    switch (step) {
    case Step::Services:
        if (!e.status) { serviceStart = e.start; serviceEnd = e.end; return; }
        if (!serviceStart) return fail("No BE80");
        step = Step::Characteristics;
        check(ble_gattc_disc_all_chrs(conn, serviceStart, serviceEnd, characteristic, context()));
        break;
    case Step::Characteristics:
        if (!e.status) {
            if (rx && e.start > rx && e.start <= rxEnd) rxEnd = e.start - 1;
            if (e.uuid == 0xBE81) tx = e.end;
            if (e.uuid == 0xBE82) { rx = e.end; rxEnd = serviceEnd; }
            return;
        }
        Serial.printf("[BE80] BE81=%04X BE82=%04X end=%04X\n", tx, rx, rxEnd);
        if (!tx || !rx || rxEnd <= rx) return fail("No BE81/82");
        step = Step::Descriptors;
        check(ble_gattc_disc_all_dscs(conn, rx, rxEnd, descriptor, context()));
        break;
    case Step::Descriptors: {
        if (!e.status) { cccd = e.start; return; }
        if (!cccd) return fail("No BE82 CCCD");
        step = Step::Subscribe;
        const uint8_t on[] = {1, 0};
        Serial.printf("[BE80] BE82 CCCD=%04X write request; waiting for ATT response\n", cccd);
        check(ble_gattc_write_flat(conn, cccd, on, sizeof(on), written, context()));
        break;
    }
    default: break;
    }
}

void writeNext() {
    if (waiting || !peer::connected()) return;
    if (offset == writing.size()) {
        writing = buttons.takeFrame();
        offset = 0;
        if (writing.empty()) return;
        Serial.printf("[BE80] TX code=%u bytes=%u\n", writing[ucd2::PlainHeaderSize], unsigned(writing.size()));
    }
    const uint16_t conn = handle;
    const uint16_t mtu = ble_att_mtu(conn);
    if (mtu < 23) return fail("Invalid MTU");
    const size_t n = std::min<size_t>(std::min<size_t>(206, mtu - 3), writing.size() - offset);
    if (!peer::connected()) return;
    waiting = true;
    check(ble_gattc_write_flat(conn, tx, writing.data() + offset, n, written, context()));
    offset += n;
}
}  // namespace

namespace peer {
bool begin() {
    events = xQueueCreate(20, sizeof(Event));
    if (!events) return false;
    // Install the listener before the existing Mini advertiser accepts a peer.
    NimBLEDevice::init("Insta360 Mini Remote");
    NimBLEDevice::setCustomGapHandler(gap);
    mini_hid::begin(pairing::configure, ce80::install);
    if (!mini_hid::status().available) return false;
    auto* server = NimBLEDevice::getServer();
    auto* hid = server ? server->getServiceByUUID("1812") : nullptr;
    if (!hid) return false;
    for (auto* input : hid->getCharacteristics("2a4d")) {
        auto* ref = input->getDescriptorByUUID("2908");
        if (!ref) continue;
        const auto bytes = ref->getValue();
        if (bytes.size() != 2 || bytes[1] != 1) continue;
        if (bytes[0] == 1) r1 = input->getHandle();
        if (bytes[0] == 2) r2 = input->getHandle();
        Serial.printf("[LAB] R%u value=%04X ref2908=%02X %02X\n", bytes[0], input->getHandle(), bytes[0], bytes[1]);
    }
    return r1 != 0 && r2 != 0;
}

void printHandshake() {
    lab_att::print();
    ce80::print();
    Serial.printf("[LAB] notify enables(write/restore) R1=%u/%u R2=%u/%u\n",
                  r1Writes.load(), r1Restores.load(), r2Writes.load(), r2Restores.load());
    if (attempted) Serial.printf("[BE80] BE82 RX=%u heartbeat=%u\n", notifications, heartbeats);
}

bool connected() { return handle != None && generation == current; }
uint32_t session() { return current; }
uint32_t subscription() { return changes; }
bool shutterSubscribed() { return connected() && subscribed; }

bool sendEdge(uint8_t value) {
    const uint16_t conn = handle;
    if (selected() || !shutterSubscribed() || !mini_hid::status().secure) return false;
    auto* om = ble_hs_mbuf_from_flat(&value, 1);
    if (!om) return false;
    const int rc = ble_gatts_notify_custom(conn, r1, om);
    Serial.printf("[LAB] R1 value=%02X notify rc=%d\n", value, rc);
    return rc == 0;
}

bool canProbe() { return connected() && !attempted; }
bool probe() {
    if (!canProbe()) return false;
    attempted = true;
    serviceStart = serviceEnd = tx = rx = rxEnd = cccd = 0;
    step = Step::Services;
    Serial.printf("[BE80] discovery on incoming conn=%u mtu=%u\n", handle.load(), ble_att_mtu(handle));
    check(ble_gattc_disc_all_svcs(handle, service, context()));
    return true;
}

bool selected() { return step != Step::Hid; }
bool probeFailed() { return step == Step::Error; }
void returnToHid() {
    // Never reroute or repeat a mutating command on error. Require an
    // explicit gesture and a new connection before a new discovery attempt.
    if (probeFailed()) step = Step::Hid;
}
bool press(lab::Buttons::Key key) {
    return connected() && step == Step::Active && !waiting && buttons.press(key, millis());
}

const char* label() {
    if (step == Step::Reconnect) return "Reconnect";
    if (step == Step::Active) return buttons.label();
    if (step == Step::Error) return reason;
    if (step == Step::Hid) return "HID";
    return "Discovering";
}
const char* result() {
    if (step == Step::Reconnect) return "Wait for disconnect";
    if (step == Step::Error) return "Hold B for HID";
    if (step == Step::Active && buttons.ready()) return *buttons.result() ? buttons.result() : "Model confirmed";
    return "Please wait";
}

void update() {
    if (current != generation) {
        current = generation;
        step = Step::Hid;
        buttons = {};
        receiver.clear();
        writing.clear();
        offset = 0;
        waiting = false;
        attempted = false;
        notifications = heartbeats = 0;
        overflow = false;
    }
    if (overflow.exchange(false) && selected() && step != Step::Error && step != Step::Reconnect)
        return closeProbe("Queue full");
    Event e;
    while (xQueueReceive(events, &e, 0) == pdTRUE) process(e);
    if (!connected() || !selected() || step == Step::Error || step == Step::Reconnect) return;
    if (step != Step::Active || waiting) {
        if (lab::due(millis(), deadline)) closeProbe("GATT timeout");
        return;
    }
    buttons.tick(millis());
    if (buttons.failed()) return fail(buttons.result());
    writeNext();
}
}  // namespace peer
