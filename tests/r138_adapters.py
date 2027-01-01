from pathlib import Path
import tempfile, subprocess
root = Path.cwd()
dmx = root.parent / "ESPHome_fork_v5-next/esphome/components/dmx"
pkg = next(root.parent.glob("*r137_package"))
with tempfile.TemporaryDirectory() as temp:
    d = Path(temp)
    (d / "stdbool.h").touch()
    factory = d / "esphome/components/ota/ota_backend_factory.h"
    factory.parent.mkdir(parents=True)
    factory.write_text("""
#pragma once
#include <memory>
#include <cstdint>
namespace esphome::ota {
enum { OTA_RESPONSE_OK = 0 };
inline unsigned reboot_holds = 0;
inline bool update_active = false;
struct UpdateLock {
  bool held = false;
  ~UpdateLock() { release(); }
  bool is_held() const { return held; }
  bool try_acquire() {
    if (update_active) return false;
    return held = update_active = true;
  }
  void release() { if (held) held = update_active = false; }
  void hold_until_reboot() { assert(held); ++reboot_holds; held = false; }
};
inline unsigned backend_writes = 0;
inline unsigned backend_aborts = 0;
inline bool fail_flash_begin = false;
inline int end_result = OTA_RESPONSE_OK;
inline uint8_t last_byte = 0;
struct Backend {
  UpdateLock lock;
  int begin(size_t) { return lock.try_acquire() ? 0 : 1; }
  int begin_with_reservation(size_t, bool (*reserve)(void *), void *ctx) {
    if (!lock.try_acquire()) return 1;
    if (reserve(ctx)) return fail_flash_begin ? 1 : OTA_RESPONSE_OK;
    hold_update_until_reboot();
    return 1;
  }
  int write(uint8_t *bytes, size_t) { last_byte = bytes[0]; ++backend_writes; return 0; }
  int end() {
    if (end_result == OTA_RESPONSE_OK) hold_update_until_reboot();
    return end_result;
  }
  void hold_update_until_reboot() { lock.hold_until_reboot(); }
  void abort() { if (lock.is_held()) ++backend_aborts; }
};
using OTABackendPtr = std::unique_ptr<Backend>;
inline auto make_ota_backend() { return std::make_unique<Backend>(); }
}
""")
    (d / "esp_netif.h").write_text("""
#pragma once
#include <cstdint>
struct esp_netif_t {};
struct addr_t { uint32_t addr; };
struct esp_netif_ip_info_t { addr_t ip, netmask, gw; };
struct esp_netif_dns_info_t { struct { int type; struct {addr_t ip4;} u_addr; } ip; };
enum esp_netif_dns_type_t {ESP_NETIF_DNS_MAIN,ESP_NETIF_DNS_BACKUP,ESP_NETIF_DNS_FALLBACK};
enum {ESP_OK=0,ESP_IPADDR_TYPE_V4=0};
inline int esp_netif_get_mac(esp_netif_t*,uint8_t*) {return 0;}
inline int change_after = 0;
inline uint32_t current_address = 0x0100000a;
inline int esp_netif_get_ip_info(esp_netif_t*,esp_netif_ip_info_t *info) {
  *info = {};
  info->ip.addr = change_after && --change_after == 0 ? 0x0200000a : current_address;
  info->netmask.addr = 0x00ffffff;
  return 0;
}
inline int esp_netif_get_dns_info(esp_netif_t*,esp_netif_dns_type_t,esp_netif_dns_info_t*) {return -1;}
""")
    source = d / "check.cpp"
    for name, body in {
        "esp_timer.h": "inline long long esp_timer_get_time() { return 100; }",
        "esphome/core/log.h": "#define ESP_LOGW(...) ((void)0)",
        "esphome/components/sensor/sensor.h":
            "namespace esphome::sensor { struct Sensor { unsigned updates{}; float value{}; void publish_state(float x) { ++updates; value=x; } }; }",
    }.items():
        header = d/name
        header.parent.mkdir(exist_ok=True, parents=True)
        header.write_text("#pragma once"+chr(10)+body+chr(10))
    wifi_header = d / "esphome/components/wifi/wifi_component.h"
    wifi_header.parent.mkdir(parents=True, exist_ok=True)
    # Compile against the current ESPHome listener declaration. Reuse the
    # existing host Wifi instance without adding a second network implementation.
    wifi_source = (dmx.parent/"wifi/wifi_component.h").read_text()
    pos = wifi_source.index("class WiFiIPStateListener {")
    api = wifi_source[pos:wifi_source.index("};",pos)+2]
    wifi_header.write_text("""#pragma once
#include <array>
namespace esphome::network {
class IPAddress {};
using IPAddresses = std::array<IPAddress, 5>;
}
namespace esphome::wifi {
""" + api + """
}
struct Wifi {
  esphome::wifi::WiFiIPStateListener *listener{};
  void add_ip_state_listener(esphome::wifi::WiFiIPStateListener *l) { listener = l; }
  esp_netif_t link;
  bool connected = true;
  mutable unsigned samples = 0;
  bool is_connected() const { ++samples; return connected; }
  esp_netif_t *get_esp_netif_sta() { return &link; }
};
namespace esphome::wifi { inline Wifi *global_wifi_component = nullptr; }
""")
    source.write_text("""
#include <utility>
#include <cassert>
#include "dmx_network_esp32.h"
#include "dmx_network_service.h"
#include "dmx_controller_owner.h"
#include "dmx_static_controller.h"
#include "dmx_ota_provider.h"
#ifdef ESP_DMX_V53_OTA
using namespace esphome::dmx;
#ifdef USE_DMX_RDM_NETWORK
static v52_network_ops_t registered_network;
extern "C" bool rdm_v52_register_network(dmx_port_t port, const v52_network_ops_t *ops) {
  assert(port == 0 && !registered_network.acquire);
  registered_network = *ops;
  return true;
}
#endif
struct Product {
  bool trusted = true;
  bool journal_ok = true;
  bool durable = true;
  unsigned reservations = 0;
  uint8_t *rx = nullptr;
  bool authorize(const v53_manifest_t &) { return true; }
  bool reserve_durable(const v53_manifest_t &) {
    assert(esphome::ota::update_active);
    ++reservations;
    return durable;
  }
  bool authenticate_chunk(uint64_t,const uint8_t *,size_t) {
    if (rx) *rx = 99;
    return trusted;
  }
  bool verify_image(const v53_manifest_t &) { return true; }
  bool record_activation_intent(const v53_manifest_t &) { return journal_ok; }
  bool record_abort() { return journal_ok; }
};
#endif
int main() {
#ifdef ESP_DMX_V53_OTA
  struct PersonalityProbe : DMXRdmPersonalitySensor {
    using DMXRdmPersonalitySensor::publish_bytes;
    using DMXRdmPersonalitySensor::pid;
  } personality;
  assert(personality.pid() == 0x00e0);
  uint8_t pair[] = {2, 3};
  personality.publish_bytes(pair, 2);
  assert(personality.value == 2);
  pair[1] = 1;
  personality.publish_bytes(pair, 2);
  assert(std::isnan(personality.value));
  pair[0] = 1;
  personality.publish_bytes(pair, 2);
  assert(personality.value == 1 && personality.updates == 3);
  struct AddressProbe : DMXRdmAddressSensor {
    using DMXRdmAddressSensor::publish_bytes;
    using DMXRdmAddressSensor::unavailable_;
  } address_probe;
  address_probe.unavailable_();
  address_probe.unavailable_();
  assert(address_probe.updates == 1 && std::isnan(address_probe.value));
  uint8_t address_bytes[] = {2, 0};
  address_probe.publish_bytes(address_bytes, 2);
  assert(address_probe.updates == 2 && address_probe.value == 512);
  address_probe.unavailable_();
  assert(address_probe.updates == 3 && std::isnan(address_probe.value));
  DMXStaticController upstream;
  DMXStaticController::GatewayTicket empty_ticket;
  assert(!empty_ticket.pending());
  DMXStaticController::GatewayRead pending_read;
  assert(!upstream.admit_read(pending_read, 1, 1, {}));
  struct UpstreamSink {
    bool complete(uint64_t, uint64_t, uint16_t, uint64_t, uint16_t, uint16_t,
                  v51_tx_state_t, uint16_t, const uint8_t *, size_t) {
      assert(false);
      return false;
    }
  } terminal;
  assert(!upstream.publish_read(pending_read, terminal));
  assert(!upstream.cancel_gateway(empty_ticket));
  esphome::sensor::Sensor inventory_count;
  DMXRdmAddressSensor gateway_entity;
  constexpr uint64_t downstream_uid = UINT64_C(0x000100000001);
  gateway_entity.configure(downstream_uid + 1, 0, 1000);
  upstream.configure(2, 1, 1000, 1000, 100, 100, 16);
  upstream.configure_inventory(1, &inventory_count);
  upstream.add(&gateway_entity);
  assert(upstream.start(static_cast<dmx_port_t>(0)));
  auto &gateway = *upstream.owner()->state();
  gateway.generation = 1;
  gateway.full = true;
  gateway.scan.state = V51_DISC_DONE;
  gateway.entries[0].present = true;
  gateway.entries[0].seen_generation = 1;
  gateway.entries[0].uid = downstream_uid;
  upstream.service();
  assert(inventory_count.value == 1);
  v51_tx_request_t read_request{};
  read_request.uid = downstream_uid;
  read_request.pid = 0x00f0;
  read_request.cc = 0x20;
  read_request.deadline_us = 100000;
  read_request.max_requests = 1;
  read_request.wire_cost_us = read_request.poll_interval_us = 1000;
  assert(!upstream.admit_read(pending_read, 7, 2, read_request));
  assert(upstream.admit_read(pending_read, 7, 1, read_request));
  assert(!upstream.scan());
  v51_tx_action_t gateway_action{};
  assert(v51_tx_take(&gateway.tx, 100, 10000, &gateway_action));
  v51_tx_reply_t lost{};
  lost.ticket = gateway_action.ticket;
  assert(v51_tx_complete(&gateway.tx, &lost, 100));
  struct GatewaySink {
    DMXStaticController &controller;
    DMXStaticController::GatewayRead &read;
    unsigned calls{0};
    bool complete(uint64_t token, uint64_t generation, uint16_t endpoint, uint64_t uid,
                  uint16_t pid, uint16_t sd, v51_tx_state_t state, uint16_t,
                  const uint8_t *, size_t size) {
      assert(token == 7 && generation == 1 && endpoint == 1 && uid == UINT64_C(0x000100000001));
      assert(pid == 0x00f0 && sd == 0 && state == V51_TIMEOUT && size == 0);
      assert(!controller.publish_read(read, *this));
      assert(!controller.cancel_gateway(read.ticket));
      return ++calls == 2;
    }
  } gateway_sink{upstream, pending_read};
  auto gateway_proof = [](void *ctx, const v51_tx_slot_t &slot) {
    return slot.quarantine && slot.id == *static_cast<const uint64_t *>(ctx);
  };
  assert(!upstream.publish_read(pending_read, gateway_sink));
  uint64_t wrong_id = gateway_action.id + 1;
  assert(!upstream.publish_read(pending_read, gateway_sink, gateway_proof, &wrong_id));
  assert(gateway_sink.calls == 0 && pending_read.ticket.pending());
  assert(!upstream.publish_read(pending_read, gateway_sink, gateway_proof, &gateway_action.id));
  assert(gateway_sink.calls == 1 && pending_read.upstream_token == 7 && !upstream.scan());
  assert(upstream.publish_read(pending_read, gateway_sink, gateway_proof, &gateway_action.id));
  assert(gateway_sink.calls == 2 && !pending_read.ticket.pending() && pending_read.upstream_token == 0);
  assert(upstream.admit_read(pending_read, 8, 1, read_request));
  assert(v51_tx_take(&gateway.tx, 100, 10000, &gateway_action));
  uint8_t address_reply[] = {2, 0};
  v51_tx_reply_t ack{};
  ack.ticket = gateway_action.ticket;
  ack.received_us = 100;
  ack.uid = downstream_uid;
  ack.pid = read_request.pid;
  ack.cc = 0x21;
  ack.pdl = sizeof(address_reply);
  ack.pd = address_reply;
  ack.wire_valid = ack.payload_valid = true;
  assert(v51_tx_complete(&gateway.tx, &ack, 100));
  struct GatewayAck {
    bool complete(uint64_t token, uint64_t generation, uint16_t endpoint, uint64_t uid,
                  uint16_t pid, uint16_t sd, v51_tx_state_t state, uint16_t,
                  const uint8_t *pd, size_t size) {
      return token == 8 && generation == 1 && endpoint == 1 && uid == UINT64_C(0x000100000001) &&
             pid == 0x00f0 && sd == 0 && state == V51_OK && size == 2 && pd[0] == 2 && pd[1] == 0;
    }
  } gateway_ack;
  assert(upstream.publish_read(pending_read, gateway_ack));
  DMXStaticController::GatewayIngress ingress, other_ingress;
  struct IngressResult {
    unsigned calls{0};
    bool ready{false};
  } ingress_result;
  auto completion = [](void *ctx, uint64_t token, uint64_t generation, uint16_t endpoint, uint64_t uid,
                       uint16_t pid, uint16_t sd, v51_tx_state_t state, uint16_t, const uint8_t *pd, size_t size) {
    auto &result = *static_cast<IngressResult *>(ctx);
    assert(generation == 1 && endpoint == 1 && uid == UINT64_C(0x000100000001) && pid == 0x00f0 && sd == 0);
    if (token == 9)
      assert(state == V51_OK && size == 2 && pd[0] == 2 && pd[1] == 0);
    else if (token == 10)
      assert(state == V51_TIMEOUT && size == 0 && !pd);
    else
      assert(token == 11 && state == V51_CANCELLED && size == 0);
    ++result.calls;
    return result.ready;
  };
  assert(!upstream.forward_read(ingress, 9, 2, downstream_uid, 0, 0x00f0, completion, &ingress_result));
  assert(upstream.forward_read(ingress, 9, 1, downstream_uid, 0, 0x00f0, completion, &ingress_result));
  assert(ingress.pending());
  IngressResult rejected_result;
  assert(!upstream.forward_read(other_ingress, 10, 1, downstream_uid, 0, 0x00f0, completion, &rejected_result));
  assert(!upstream.cancel_forwarded_read(ingress, 10));
  assert(v51_tx_take(&gateway.tx, 100, 10000, &gateway_action));
  ack.ticket = gateway_action.ticket;
  assert(v51_tx_complete(&gateway.tx, &ack, 100));
  upstream.service();
  upstream.service();
  assert(ingress_result.calls == 1 && !upstream.scan());
  assert(!upstream.complete_forwarded_read(ingress, 10));
  ingress_result.ready = true;
  assert(upstream.complete_forwarded_read(ingress, 9));
  assert(!ingress.pending() && rejected_result.calls == 0 && !other_ingress.pending());
  assert(!upstream.forward_read(ingress, 9, 1, downstream_uid, 0, 0x00f0, completion, &ingress_result));
  assert(upstream.forward_read(ingress, 10, 1, downstream_uid, 0, 0x00f0, completion, &ingress_result));
  assert(v51_tx_take(&gateway.tx, 100, 10000, &gateway_action));
  lost.ticket = gateway_action.ticket;
  assert(v51_tx_complete(&gateway.tx, &lost, 100));
  upstream.service();
  upstream.service();
  assert(ingress_result.calls == 3 && !upstream.scan());
  assert(ingress.pending());
  assert(!upstream.complete_forwarded_read(ingress, 10));
  assert(upstream.complete_forwarded_read(ingress, 10, gateway_proof, &gateway_action.id));
  assert(ingress_result.calls == 3 && !ingress.pending());
  assert(upstream.forward_read(ingress, 11, 1, downstream_uid, 0, 0x00f0, completion, &ingress_result));
  upstream.close_gateway();
  assert(ingress_result.calls == 4 && !ingress.pending() && !upstream.scan());
  upstream.close_gateway();
  assert(ingress_result.calls == 4 && !upstream.complete_forwarded_read(ingress, 11));
  assert(!upstream.forward_read(ingress, 12, 1, downstream_uid, 0, 0x00f0, completion, &ingress_result));
  DMXControllerOwner downstream;
  uint64_t stable[2]{}, scratch[2]{};
  v54_pinned_t inventory{};
  inventory.storage = stable;
  inventory.capacity = 2;
  assert(!downstream.publish_scan(static_cast<dmx_port_t>(0), 1, inventory, scratch, 2));
  assert(inventory.view.generation == 0);
  v51_native_controller_ops_t native{};
  static uint64_t owner_clock = 100;
  native.clock_us = [](void *) -> uint64_t { return owner_clock; };
  native.validate = [](void *, const v51_tx_action_t *, const v51_tx_reply_t *) { return false; };
  native.queue_sink = [](void *, const v51_tx_reply_t *) { return false; };
  native.correlate = native.validate;
  v51_tx_slot_t slots[1]{};
  v51_owner_entry_t entries[2]{};
  rdm_raw_reply_t workspace{};
  auto port = static_cast<dmx_port_t>(0);
  assert(downstream.init(port, slots, 1, entries, 2, &workspace, native));
  auto *bus = downstream.state();
  bus->generation = 1;
  bus->full = true;
  bus->scan.state = V51_DISC_PARTIAL;
  assert(!downstream.publish_scan(port, 1, inventory, scratch, 2));
  bus->scan.state = V51_DISC_DONE;
  for (size_t i = 0; i < 2; ++i) {
    entries[i].present = true;
    entries[i].seen_generation = 1;
    entries[i].uid = (UINT64_C(1) << 32) + 2 - i;
  }
  assert(!downstream.publish_scan(port, 1, inventory, scratch, 1));
  assert(downstream.publish_scan(port, 1, inventory, scratch, 2));
  const auto *held = v54_pin_inventory(&inventory);
  assert(held && held->responders.count == 2 && stable[0] < stable[1]);
  entries[0].seen_generation = 0;
  assert(!downstream.publish_scan(port, 1, inventory, scratch, 2));
  assert(v54_unpin_inventory(&inventory, 1));
  assert(downstream.publish_scan(port, 1, inventory, scratch, 2));
  assert(inventory.view.responders.count == 1);
  v51_tx_request_t request{};
  request.uid = stable[0];
  request.cc = 0x30;
  request.pid = 0x1000;
  request.deadline_us = 100000;
  request.max_requests = 1;
  request.wire_cost_us = 1000;
  request.poll_interval_us = 1000;
  uint8_t invalid[2] = {2, 1};
  request.pd = invalid;
  request.pdl = 1;
  uint64_t ticket = 0;
  assert(!v51_tx_submit(&bus->tx, &request, 100, &ticket));
  for (uint16_t pid = 0x0600; pid <= 0x0602; ++pid) {
    request.pid = pid;
    assert(!v51_tx_submit(&bus->tx, &request, 100, &ticket));
    for (uint8_t value : {0, 1}) {
      invalid[0] = value;
      assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
      assert(v51_tx_cancel(&bus->tx, ticket));
      assert(v51_tx_release(&bus->tx, ticket, false));
    }
    invalid[0] = 2;
  }
  for (uint16_t pid : {0x0403, 0x0404, 0x1010, 0x1001}) {
    request.pid = pid;
    for (unsigned value = 0; value < 256; ++value) {
      invalid[0] = value;
      bool allowed = pid == 0x1001 ? (value == 1 || value == 255) :
                     pid == 0x1010 ? (value < 3 || value == 255) :
                     (value < 4 || (value >= 128 && value <= 223) ||
                      (pid == 0x0403 && (value == 4 || value == 127)));
      assert(v51_tx_submit(&bus->tx, &request, 100, &ticket) == allowed);
      if (allowed) {
        assert(v51_tx_cancel(&bus->tx, ticket));
        assert(v51_tx_release(&bus->tx, ticket, false));
      }
    }
  }
  invalid[0] = 2;
  request.pid = 0x00e0;
  invalid[0] = 0;
  assert(!v51_tx_submit(&bus->tx, &request, 100, &ticket));
  request.cc = 0x20;
  request.pid = 0x00e1;
  assert(!v51_tx_submit(&bus->tx, &request, 100, &ticket));
  invalid[0] = 255;
  assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
  assert(v51_tx_cancel(&bus->tx, ticket));
  assert(v51_tx_release(&bus->tx, ticket, false));
  request.cc = 0x30;
  invalid[0] = 2;
  for (uint16_t base : {0x0343, 0x0345, 0x0347}) {
    for (unsigned next = 0; next < 2; ++next) {
      request.cc = next ? 0x20 : 0x30;
      request.pid = base + next;
      invalid[0] = 0;
      assert(!v51_tx_submit(&bus->tx, &request, 100, &ticket));
      invalid[0] = 1;
      assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
      assert(v51_tx_cancel(&bus->tx, ticket));
      assert(v51_tx_release(&bus->tx, ticket, false));
    }
  }
  request.cc = 0x30;
  request.pid = 0x0033;
  request.sd = 1;
  for (uint8_t threshold : {0, 1, 2, 3, 4, 5, 18, 255}) {
    invalid[0] = threshold;
    const bool allowed = !threshold || (threshold >= 2 && threshold <= 4);
    assert(v51_tx_submit(&bus->tx, &request, 100, &ticket) == allowed);
    if (allowed) {
      assert(v51_tx_cancel(&bus->tx, ticket));
      assert(v51_tx_release(&bus->tx, ticket, false));
    }
  }
  request.sd = 0;
  request.cc = 0x20;
  request.pid = 0x0030;
  invalid[0] = 5;
  assert(!v51_tx_submit(&bus->tx, &request, 100, &ticket));
  request.cc = 0x30;
  request.pid = 0x0500;
  invalid[0] = 3;
  assert(!v51_tx_submit(&bus->tx, &request, 100, &ticket));
  invalid[0] = 2;
  assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
  assert(v51_tx_cancel(&bus->tx, ticket));
  assert(v51_tx_release(&bus->tx, ticket, false));
  request.cc = 0x20;
  request.pid = 0x0200;
  invalid[0] = 255;
  assert(!v51_tx_submit(&bus->tx, &request, 100, &ticket));
  invalid[0] = 254;
  uint8_t response[260]{};
  request.result = response;
  request.result_capacity = sizeof(response);
  assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
  v51_tx_action_t selector_action{};
  assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
  invalid[0] = 1;
  uint8_t mismatched[13] = {1};
  v51_tx_reply_t reply{};
  reply.ticket = selector_action.ticket;
  reply.uid = request.uid;
  reply.pid = request.pid;
  reply.cc = 0x21;
  reply.wire_valid = reply.payload_valid = true;
  reply.received_us = 100;
  reply.pd = mismatched;
  reply.pdl = sizeof(mismatched);
  assert(v51_tx_complete(&bus->tx, &reply, 100));
  assert(v51_tx_find(&bus->tx, ticket)->state == V51_PROTOCOL);
  assert(v51_tx_release(&bus->tx, ticket, true));
  request.cc = 0x30;
  request.cc = 0x20;
  for (uint16_t pid : {0x0051, 0x0057, 0x0121}) {
    request.pid = reply.pid = pid;
    request.pdl = 2;
    request.pd = invalid;
    uint8_t bytes[20] = {0, 1};
    reply.pd = bytes;
    reply.pdl = pid == 0x0051 ? 20 : 2;
    for (unsigned index = 0; index < 2; ++index) {
      invalid[0] = 0;
      invalid[1] = 1;
      assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
      assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
      reply.ticket = selector_action.ticket;
      bytes[index] ^= 1;
      assert(v51_tx_complete(&bus->tx, &reply, 100));
      assert(v51_tx_find(&bus->tx, ticket)->state == V51_PROTOCOL);
      assert(v51_tx_release(&bus->tx, ticket, true));
      bytes[index] ^= 1;
    }
  }
  // TEST_DATA GET pattern, SET loopback, and the maximum pattern length.
  uint8_t test_request[2] = {0, 3};
  uint8_t test_reply[3] = {0, 1, 2};
  request.pid = reply.pid = 0x0016;
  request.cc = 0x20;
  request.pd = test_request;
  request.pdl = 2;
  reply.cc = 0x21;
  reply.pd = test_reply;
  reply.pdl = 3;
  test_request[0] = 0x10;
  test_request[1] = 1;
  assert(!v51_tx_submit(&bus->tx, &request, 100, &ticket));
  test_request[0] = 0;
  test_request[1] = 3;
  for (int variant = 0; variant < 3; ++variant) {
    test_reply[2] = variant == 1 ? 3 : 2;
    reply.pdl = variant == 2 ? 2 : 3;
    assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
    assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
    reply.ticket = selector_action.ticket;
    assert(v51_tx_complete(&bus->tx, &reply, 100));
    assert(v51_tx_find(&bus->tx, ticket)->state == (variant == 0 ? V51_OK : V51_PROTOCOL));
    assert(v51_tx_release(&bus->tx, ticket, true));
  }
  uint8_t pattern[231];
  for (size_t i = 0; i < sizeof(pattern); ++i) pattern[i] = (uint8_t)i;
  test_request[1] = 232;
  request.allow_overflow = true;
  request.max_requests = 2;
  reply.pd = pattern;
  reply.pdl = sizeof(pattern);
  reply.response_type = 3;
  assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
  assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
  reply.ticket = selector_action.ticket;
  assert(v51_tx_complete(&bus->tx, &reply, 100));
  assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
  reply.ticket = selector_action.ticket;
  uint8_t final_byte = 231;
  reply.pd = &final_byte;
  reply.pdl = 1;
  reply.response_type = 0;
  assert(v51_tx_complete(&bus->tx, &reply, 100));
  assert(v51_tx_find(&bus->tx, ticket)->state == V51_OK);
  assert(v51_tx_release(&bus->tx, ticket, false));
  request.allow_overflow = false;
  request.max_requests = 1;
  request.cc = 0x30;
  request.pd = test_reply;
  request.pdl = 3;
  reply.cc = 0x31;
  uint8_t loopback[3] = {0, 1, 2};
  reply.pd = loopback;
  reply.pdl = 3;
  for (int variant = 0; variant < 3; ++variant) {
    loopback[2] = variant == 1 ? 3 : 2;
    reply.pdl = variant == 2 ? 2 : 3;
    assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
    assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
    reply.ticket = selector_action.ticket;
    assert(v51_tx_complete(&bus->tx, &reply, 100));
    assert(v51_tx_find(&bus->tx, ticket)->state == (variant == 0 ? V51_OK : V51_PROTOCOL));
    assert(v51_tx_release(&bus->tx, ticket, true));
  }
  request.cc = 0x20;
  reply.cc = 0x21;
  auto field_check = [&](uint16_t pid, uint8_t cc, uint8_t *input, uint8_t size,
                         uint8_t *answer, uint8_t count, bool accepted) {
    request.pid = reply.pid = pid;
    request.cc = cc;
    reply.cc = cc + 1;
    request.pd = input;
    request.pdl = size;
    reply.pd = answer;
    reply.pdl = count;
    if (cc == 0x30 && !accepted) {
      assert(!v51_tx_submit(&bus->tx, &request, 100, &ticket));
      return;
    }
    assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
    assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
    reply.ticket = selector_action.ticket;
    assert(v51_tx_complete(&bus->tx, &reply, 100));
    const auto *done = v51_tx_find(&bus->tx, ticket);
    assert(done->state == (accepted ? V51_OK : V51_PROTOCOL));
    assert(done->length == (accepted ? count : 0));
    assert(v51_tx_release(&bus->tx, ticket, true));
  };
  for (uint8_t code : {0, 1, 2, 3, 127, 128, 255}) {
    field_check(0x0650, 0x30, &code, 1, nullptr, 0, code <= 1);
    for (uint16_t pid : {0x0650, 0x1051, 0x0654})
      field_check(pid, 0x20, nullptr, 0, &code, 1, code <= (pid == 0x0650 ? 2 : 1));
    for (uint16_t pid : {0x0210, 0x0211}) {
      request.pid = pid;
      request.pd = &code;
      request.pdl = 1;
      if (code < 128) {
        assert(!v51_tx_submit(&bus->tx, &request, 100, &ticket));
      } else {
        field_check(pid, 0x20, &code, 1, &code, 1, true);
      }
    }
  }
  uint8_t tags[34];
  memset(tags, 'a', sizeof(tags));
  field_check(0x0653, 0x30, tags, 32, nullptr, 0, true);
  tags[31] = 0;
  field_check(0x0653, 0x30, tags, 32, nullptr, 0, false);
  tags[31] = 'a';
  field_check(0x0651, 0x20, nullptr, 0, tags, 32, false);
  tags[33] = 0;
  field_check(0x0651, 0x20, nullptr, 0, tags, 34, false);
  tags[32] = 0;
  field_check(0x0651, 0x20, nullptr, 0, tags, 33, true);
  uint8_t pair_tags[] = {'a', 0, 'a', 0};
  field_check(0x0651, 0x20, nullptr, 0, pair_tags, 4, false);
  pair_tags[2] = 'A';
  field_check(0x0651, 0x20, nullptr, 0, pair_tags, 4, true);
  field_check(0x0651, 0x20, nullptr, 0, nullptr, 0, true);
  request.allow_overflow = true;
  request.max_requests = 2;
  for (bool duplicate : {false, true}) {
    assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
    for (int page = 0; page < 2; ++page) {
      assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
      reply.ticket = selector_action.ticket;
      reply.response_type = page ? 0 : 3;
      reply.pd = pair_tags + (page && !duplicate ? 2 : 0);
      reply.pdl = 2;
      assert(v51_tx_complete(&bus->tx, &reply, 100));
    }
    const auto *done = v51_tx_find(&bus->tx, ticket);
    assert(done->state == (duplicate ? V51_PROTOCOL : V51_OK));
    assert(done->length == (duplicate ? 0 : 4));
    assert(v51_tx_release(&bus->tx, ticket, true));
  }
  request.allow_overflow = false;
  request.max_requests = 1;
  // E1.37-1 DIMMER_INFO. Exercise both limits across a byte carry.
  uint8_t dimmer_info[] = {0, 255, 1, 0, 0xff, 0xfe, 0xff, 0xff, 0, 1, 0};
  for (uint8_t bits : {0, 1, 16, 17, 255}) {
    dimmer_info[9] = bits;
    field_check(0x0340, 0x20, nullptr, 0, dimmer_info, 11, bits == 1 || bits == 16);
  }
  dimmer_info[9] = 16;
  for (unsigned base : {0, 4}) {
    uint8_t *limits = dimmer_info + base;
    uint8_t saved[4];
    memcpy(saved, limits, 4);
    memcpy(limits, limits + 2, 2);
    field_check(0x0340, 0x20, nullptr, 0, dimmer_info, 11, true);
    memcpy(limits + 2, saved, 2);
    field_check(0x0340, 0x20, nullptr, 0, dimmer_info, 11, false);
    memcpy(limits, saved, 4);
  }
  uint8_t minimum_levels[] = {0xff, 0xff, 0, 0, 0};
  for (uint8_t flag : {0, 1, 2, 255}) {
    dimmer_info[10] = minimum_levels[4] = flag;
    field_check(0x0340, 0x20, nullptr, 0, dimmer_info, 11, flag <= 1);
    field_check(0x0341, 0x20, nullptr, 0, minimum_levels, 5, flag <= 1);
    field_check(0x0341, 0x30, minimum_levels, 5, nullptr, 0, flag <= 1);
  }
  uint8_t pins[4] = {};
  for (unsigned offset : {0, 2}) {
    for (unsigned value : {0, 9999, 10000, 65535}) {
      pins[offset] = value >> 8;
      pins[offset + 1] = (uint8_t)value;
      field_check(0x0640, 0x30, pins, 4, nullptr, 0, value <= 9999);
      if (!offset) field_check(0x0640, 0x20, nullptr, 0, pins, 2, value <= 9999);
    }
    pins[offset] = pins[offset + 1] = 0;
  }
  uint8_t lock_state[2] = {};
  for (uint8_t states : {0, 1, 254, 255}) {
    lock_state[1] = states;
    for (uint8_t current : {0, 1, 254, 255}) {
      lock_state[0] = current;
      field_check(0x0641, 0x20, nullptr, 0, lock_state, 2, current <= states);
    }
  }
  auto rejected_selector = [&](uint16_t pid, uint8_t *selector, uint8_t width) {
    request.pid = pid;
    request.cc = 0x20;
    request.pd = selector;
    request.pdl = width;
    assert(!v51_tx_submit(&bus->tx, &request, 100, &ticket));
  };
  uint8_t proxy_count[] = {255, 255, 0};
  uint8_t subscription[] = {0, 0xff};
  for (uint8_t code : {0, 1, 2, 255}) {
    proxy_count[2] = subscription[0] = code;
    field_check(0x0011, 0x20, nullptr, 0, proxy_count, 3, code <= 1);
    field_check(0x0034, 0x30, subscription, 2, nullptr, 0, code <= 1);
  }
  uint8_t sensors[] = {0, 128, 254};
  field_check(0x0034, 0x20, nullptr, 0, sensors, 3, true);
  sensors[2] = 255;
  field_check(0x0034, 0x20, nullptr, 0, sensors, 3, false);
  uint8_t threshold = 3;
  uint8_t events[18] = {};
  events[2] = 4;
  for (uint8_t level : {2, 3, 4, 0x12, 0x13, 0x14}) {
    events[11] = level;
    field_check(0x0030, 0x20, &threshold, 1, events, 18, level != 2 && level != 0x12);
  }
  threshold = 0;
  field_check(0x0030, 0x20, &threshold, 1, events, 18, false);
  field_check(0x0030, 0x20, &threshold, 1, nullptr, 0, true);
  uint8_t timer_bytes[] = {0, 1};
  for (uint8_t command : {0x20, 0x30}) {
    request.pid = reply.pid = 0x0017;
    request.cc = command;
    request.pdl = 0;
    request.pd = nullptr;
    reply.cc = command + 1;
    reply.response_type = 1;
    reply.pd = timer_bytes;
    reply.pdl = 2;
    assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
    assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
    reply.ticket = selector_action.ticket;
    assert(v51_tx_complete(&bus->tx, &reply, 100));
    assert(v51_tx_find(&bus->tx, ticket)->state == V51_PROTOCOL);
    assert(v51_tx_release(&bus->tx, ticket, true));
    reply.response_type = 0;
    uint8_t counters[19] = {};
    field_check(0x0017, command, nullptr, 0, counters, command == 0x20 ? 19 : 0, true);
  }
  uint8_t metadata_key[2] = {};
  uint8_t metadata_answer[] = {0, 0, '{', '}'};
  for (uint16_t pid : {0x0052, 0x0053}) {
    for (unsigned number : {0x7fff, 0x8000, 0xffdf, 0xffe0, 0xffff}) {
      metadata_key[0] = number >> 8;
      metadata_key[1] = (uint8_t)number;
      if (number < 0x8000 || number > 0xffdf) {
        rejected_selector(pid, metadata_key, 2);
        continue;
      }
      memcpy(metadata_answer, metadata_key, 2);
      field_check(pid, 0x20, metadata_key, 2, metadata_answer, 4, true);
      for (int octet = 0; octet < 2; ++octet) {
        metadata_answer[octet] ^= 1;
        field_check(pid, 0x20, metadata_key, 2, metadata_answer, 4, false);
        metadata_answer[octet] ^= 1;
      }
    }
  }
  metadata_key[0] = 0x80;
  metadata_key[1] = 1;
  memcpy(metadata_answer, metadata_key, 2);
  request.pid = reply.pid = 0x0053;
  request.pd = metadata_key;
  request.pdl = 2;
  request.allow_overflow = true;
  request.max_requests = 2;
  assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
  metadata_key[1] = 2;
  for (int page = 0; page < 2; ++page) {
    assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
    reply.ticket = selector_action.ticket;
    reply.response_type = page ? 0 : 3;
    reply.pd = page ? metadata_answer + 3 : metadata_answer;
    reply.pdl = page ? 1 : 3;
    assert(v51_tx_complete(&bus->tx, &reply, 100));
  }
  assert(v51_tx_find(&bus->tx, ticket)->state == V51_OK);
  assert(!memcmp(request.result, metadata_answer, 4));
  assert(v51_tx_release(&bus->tx, ticket, false));
  request.max_requests = 1;
  request.allow_overflow = false;
  // E1.20 sections 10.4.3, 10.4.7 and 10.4.8.
  uint8_t enum_key[] = {0x80, 0, 0, 0, 0, 0};
  uint8_t enum_ack[10] = {};
  for (unsigned pid : {0x7fff, 0x8000, 0xffdf, 0xffe0}) {
    enum_key[0] = pid >> 8;
    enum_key[1] = (uint8_t)pid;
    if (pid < 0x8000 || pid > 0xffdf) {
      rejected_selector(0x005a, enum_key, 6);
      continue;
    }
    memcpy(enum_ack, enum_key, 6);
    field_check(0x005a, 0x20, enum_key, 6, enum_ack, 10, true);
    for (unsigned i = 0; i < 6; ++i) {
      enum_ack[i] ^= 1;
      memset(enum_ack + 6, 255, 4);
      field_check(0x005a, 0x20, enum_key, 6, enum_ack, 10, false);
      enum_ack[i] ^= 1;
    }
    memset(enum_ack + 6, 0, 4);
  }
  enum_key[0] = 0x80;
  enum_key[1] = 0;
  memset(enum_key + 2, 255, 4);
  memcpy(enum_ack, enum_key, 6);
  memset(enum_ack + 6, 255, 4);
  field_check(0x005a, 0x20, enum_key, 6, enum_ack, 10, true);
  for (int i = 6; i < 10; ++i) {
    enum_ack[i]--;
    field_check(0x005a, 0x20, enum_key, 6, enum_ack, 10, false);
    enum_ack[i]++;
  }
  uint8_t packed_key[] = {0x80, 1, 0, 1, 0, 0, 0, 1};
  uint8_t packed_first[] = {0x80, 1, 0, 1};
  for (unsigned first : {0, 1, 0xfff0, 0xfff1, 0xffff}) {
    packed_key[4] = first >> 8;
    packed_key[5] = (uint8_t)first;
    for (unsigned count : {0, 1, 2, 0xfff1, 0xfff2, 0xffff}) {
      packed_key[6] = count >> 8;
      packed_key[7] = (uint8_t)count;
      bool legal = first <= 0xfff0 && (count == 65535 ||
                   (count >= 1 && count <= 0xfff1 - first));
      request.pid = 0x0058;
      request.cc = 0x20;
      request.pd = packed_key;
      request.pdl = 8;
      assert(v51_tx_submit(&bus->tx, &request, 100, &ticket) == legal);
      if (legal) {
        assert(v51_tx_cancel(&bus->tx, ticket));
        assert(v51_tx_release(&bus->tx, ticket, false));
      }
    }
  }
  memset(packed_key + 4, 0, 4);
  packed_key[7] = 1;
  for (uint16_t pid : {0x0058, 0x0059}) {
    const uint8_t prefix = pid == 0x0058 ? 4 : 2;
    const uint8_t width = prefix + 4;
    packed_key[prefix + 1] = 0;
    packed_key[prefix + 3] = 1;
    memcpy(packed_first, packed_key, prefix);
    field_check(pid, 0x20, packed_key, width, packed_first, prefix, true);
    for (int i = 0; i < prefix; ++i) {
      packed_first[i] ^= 1;
      field_check(pid, 0x20, packed_key, width, packed_first, prefix, false);
      packed_first[i] ^= 1;
    }
    request.allow_overflow = true;
    request.max_requests = 2;
    request.pid = reply.pid = pid;
    request.pd = packed_key;
    request.pdl = width;
    assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
    packed_key[1] ^= 1;
    uint8_t packed_tail[] = {0, 0, 4, 1, 2, 3, 4};
    for (unsigned page = 0; page < 2; ++page) {
      assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
      assert(selector_action.pd[1] == 1);
      reply.ticket = selector_action.ticket;
      reply.response_type = page ? 0 : 3;
      reply.pd = page ? packed_tail : packed_first;
      reply.pdl = page ? sizeof(packed_tail) : prefix;
      assert(v51_tx_complete(&bus->tx, &reply, 100));
    }
    const auto *packed_result = v51_tx_find(&bus->tx, ticket);
    assert(packed_result->state == V51_OK && packed_result->length == prefix + sizeof(packed_tail));
    assert(!memcmp(request.result, packed_first, prefix));
    assert(!memcmp(request.result + prefix, packed_tail, sizeof(packed_tail)));
    assert(v51_tx_release(&bus->tx, ticket, false));
    packed_key[1] ^= 1;
    request.allow_overflow = false;
    request.max_requests = 1;
  }
  // Finite index requests share the responder's first + count bound.
  uint8_t index_query[] = {0x80, 1, 0xff, 0xfe, 0, 1};
  uint8_t index_page[] = {0x80, 1, 0xff, 0xfe, 1, 7};
  field_check(0x0059, 0x20, index_query, 6, index_page, 6, true);
  index_query[5] = 2;
  rejected_selector(0x0059, index_query, 6);
  index_query[5] = 0;
  rejected_selector(0x0059, index_query, 6);
  index_query[4] = index_query[5] = 255;
  field_check(0x0059, 0x20, index_query, 6, index_page, 6, true);

  for (uint16_t pid : {0x0058, 0x0059}) {
    const bool sub = pid == 0x0058;
    const uint8_t prefix = sub ? 4 : 2;
    uint8_t records[16] = {0x80, 1};
    uint8_t *items = records + prefix;
    // Three variable-width entries, including an empty field and a
    // nonadjacent duplicate that must be caught before a SET owns a slot.
    uint8_t entries[] = {0, 0, 1, 42, 0, 7, 0, 0, 0, 2, 1, 2};
    memcpy(items, entries, sizeof(entries));
    field_check(pid, 0x30, records, prefix + 12, nullptr, 0, false);
    items[7] = 255;
    items[8] = 240;
    field_check(pid, 0x30, records, prefix + 12, nullptr, 0, true);
    for (uint8_t last : {241, 255}) {
      items[8] = last;
      field_check(pid, 0x30, records, prefix + 12, nullptr, 0, !sub);
    }
    items[8] = 240;
    for (int partial : {1, 2, 3, 4})
      field_check(pid, 0x30, records, prefix + 7 + partial, nullptr, 0, false);

    uint8_t key[8] = {0x80, 1};
    key[prefix + 2] = key[prefix + 3] = 255;
    field_check(pid, 0x20, key, prefix + 4, records, prefix + 12, true);
    items[8] = 241;
    field_check(pid, 0x20, key, prefix + 4, records, prefix + 12, !sub);
    items[8] = 240;
    for (int partial : {1, 2, 3, 4})
      field_check(pid, 0x20, key, prefix + 4, records, prefix + 7 + partial, false);

    request.allow_overflow = true;
    request.max_requests = 2;
    for (int bad_page : {-1, 0, 1}) {
      request.pid = reply.pid = pid;
      request.pd = key;
      request.pdl = prefix + 4;
      assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
      memset(request.result, 0xa5, request.result_capacity);
      uint8_t tail[] = {0, 7, 0, 0xff, 0xf0, 2, 1, 2};
      for (int page = 0; page < 2; ++page) {
        assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
        reply.ticket = selector_action.ticket;
        reply.response_type = page ? 0 : 3;
        reply.pd = page ? tail : records;
        reply.pdl = (page ? sizeof(tail) : prefix + 4) - (page == bad_page);
        assert(v51_tx_complete(&bus->tx, &reply, 100));
        if (page == bad_page) break;
      }
      const auto *done = v51_tx_find(&bus->tx, ticket);
      assert(done->state == (bad_page < 0 ? V51_OK : V51_PROTOCOL));
      assert(done->length == (bad_page < 0 ? prefix + 12u : 0u));
      if (bad_page < 0) assert(!memcmp(request.result, records, prefix + 12));
      else assert(request.result[bad_page ? prefix + 4 : 0] == 0xa5);
      assert(v51_tx_release(&bus->tx, ticket, true));
    }
    reply.response_type = 0;
    request.allow_overflow = false;
    request.max_requests = 1;
  }
  // E1.37-5 section 4.17. Root and child selectors are distinct.
  uint8_t offstage_key[] = {1, 0, 0, 0};
  uint8_t offstage_reply[23] = {};
  offstage_reply[18] = offstage_reply[19] = 255;
  for (unsigned child : {0, 1, 512, 513, 65535}) {
    offstage_key[1] = child >> 8;
    offstage_key[2] = (uint8_t)child;
    for (uint8_t personality : {0, 1, 255}) {
      offstage_key[3] = personality;
      if (child > 512 || (!child && personality)) {
        rejected_selector(0x00d4, offstage_key, 4);
        continue;
      }
      memcpy(offstage_reply, offstage_key, 4);
      field_check(0x00d4, 0x20, offstage_key, 4, offstage_reply, 23, true);
    }
  }
  offstage_key[0] = 0;
  offstage_key[1] = offstage_key[2] = offstage_key[3] = 0;
  rejected_selector(0x00d4, offstage_key, 4);
  offstage_key[0] = 255;
  memcpy(offstage_reply, offstage_key, 4);
  for (int byte = 0; byte < 4; ++byte) {
    offstage_reply[byte] ^= 1;
    field_check(0x00d4, 0x20, offstage_key, 4, offstage_reply, 23, false);
    offstage_reply[byte] ^= 1;
  }
  offstage_reply[15] = 1;
  field_check(0x00d4, 0x20, offstage_key, 4, offstage_reply, 23, false);
  offstage_reply[18] = 2;
  offstage_reply[19] = 0;
  field_check(0x00d4, 0x20, offstage_key, 4, offstage_reply, 23, true);
  offstage_reply[19] = 1;
  field_check(0x00d4, 0x20, offstage_key, 4, offstage_reply, 23, false);
  offstage_reply[19] = 0;
  offstage_reply[16] = 2;
  offstage_reply[17] = 1;
  field_check(0x00d4, 0x20, offstage_key, 4, offstage_reply, 23, false);
  // E1.37-5 section 4.16. An undefined pair must never become an ID.
  uint8_t ordinal_id = 0;
  rejected_selector(0x00e2, &ordinal_id, 1);
  uint8_t personality_id[5] = {};
  for (uint8_t ordinal : {1, 255}) {
    ordinal_id = ordinal;
    personality_id[0] = ordinal;
    for (unsigned major : {0, 0x7fff, 0x8000, 0xfffe, 0xffff}) {
      for (unsigned minor : {0, 0x7fff, 0x8000, 0xfffe, 0xffff}) {
        personality_id[1] = major >> 8;
        personality_id[2] = (uint8_t)major;
        personality_id[3] = minor >> 8;
        personality_id[4] = (uint8_t)minor;
        bool valid_pair = (major < 32768 && minor < 32768) ||
                          (major == 65535 && minor == 65535);
        field_check(0x00e2, 0x20, &ordinal_id, 1, personality_id, 5, valid_pair);
      }
    }
    personality_id[0] = 2;
    field_check(0x00e2, 0x20, &ordinal_id, 1, personality_id, 5, false);
  }
  // E1.37-1 section 3.3. Footprint precedes base. FFFF is GET-only.
  uint8_t block_reply[4] = {};
  for (unsigned base : {0, 1, 2, 511, 512, 513, 65534, 65535}) {
    block_reply[2] = base >> 8;
    block_reply[3] = (uint8_t)base;
    field_check(0x0140, 0x30, block_reply + 2, 2, nullptr, 0, base >= 1 && base <= 512);
    for (unsigned footprint : {0, 1, 2, 511, 512, 513, 65535}) {
      block_reply[0] = footprint >> 8;
      block_reply[1] = (uint8_t)footprint;
      bool fits = base == 65535 || (base && base <= 512 && footprint <= 513 - base);
      field_check(0x0140, 0x20, nullptr, 0, block_reply, 4, fits);
    }
  }
  // PERFORM_SELFTEST reports a boolean. Its SET selector has a different domain.
  for (uint8_t active : {0, 1, 2, 254, 255}) {
    field_check(0x1020, 0x20, nullptr, 0, &active, 1, active <= 1);
    field_check(0x1020, 0x30, &active, 1, nullptr, 0, true);
  }
  // Preset capture targets a single scene. Playback retains OFF and ALL.
  uint8_t capture_data[] = {0, 0, 255, 255, 0, 0, 0x80, 0};
  for (unsigned scene : {0, 1, 255, 256, 65534, 65535}) {
    capture_data[0] = scene >> 8;
    capture_data[1] = (uint8_t)scene;
    for (uint8_t width : {2, 3, 7, 8})
      field_check(0x1030, 0x30, capture_data, width, nullptr, 0,
                  (width == 2 || width == 8) && scene != 0 && scene != 65535);
    field_check(0x1031, 0x30, capture_data, 3, nullptr, 0, true);
    field_check(0x1031, 0x20, nullptr, 0, capture_data, 3, true);
  }
  for (uint8_t mode : {0, 1, 2, 127, 254, 255}) {
    field_check(0x1040, 0x20, nullptr, 0, &mode, 1, mode == 0 || mode == 255);
    field_check(0x1040, 0x30, &mode, 1, nullptr, 0, mode == 0 || mode == 255);
    field_check(0x1044, 0x20, nullptr, 0, &mode, 1, mode <= 1);
    field_check(0x1044, 0x30, &mode, 1, nullptr, 0, mode <= 1);
  }
  uint8_t preset_info[32] = {};
  preset_info[6] = 0xff;
  preset_info[7] = 0xfe;
  memset(preset_info + 16, 255, 16);
  field_check(0x1041, 0x20, nullptr, 0, preset_info, 32, true);
  for (int flag = 0; flag < 6; ++flag) {
    for (uint8_t bit : {0, 1, 2, 255}) {
      preset_info[flag] = bit;
      field_check(0x1041, 0x20, nullptr, 0, preset_info, 32, bit <= 1);
    }
    preset_info[flag] = 0;
  }
  for (int offset = 8; offset < 32; offset += 4) {
    uint8_t *range = preset_info + offset;
    const uint8_t equal_limits[] = {0, 255, 0, 255};
    memcpy(range, equal_limits, 4);
    field_check(0x1041, 0x20, nullptr, 0, preset_info, 32, true);
    range[2] = 1;
    range[3] = 0;
    field_check(0x1041, 0x20, nullptr, 0, preset_info, 32, true);
    range[0] = 1;
    range[1] = 1;
    field_check(0x1041, 0x20, nullptr, 0, preset_info, 32, false);
    memset(range, 255, 4);
  }
  uint8_t timeout_value[] = {0, 0};
  for (uint8_t byte : {0, 255}) {
    timeout_value[0] = timeout_value[1] = byte;
    field_check(0x1050, 0x20, nullptr, 0, timeout_value, 2, true);
    field_check(0x1050, 0x30, timeout_value, 2, nullptr, 0, true);
  }
  // Only the first enhanced self-test page starts with the enumeration PID.
  uint8_t selftest_page[] = {0, 0, 1, 0, 0, 0, 0, 0, 255, 255, 0xff, 0xff, 0, 0};
  for (uint8_t test_number : {0, 1, 254, 255}) {
    selftest_page[8] = test_number;
    field_check(0x1022, 0x20, nullptr, 0, selftest_page, 14, test_number != 0);
  }
  for (uint8_t status : {0, 1, 2, 3, 4, 5, 6, 7, 8, 254, 255}) {
    selftest_page[9] = status;
    field_check(0x1022, 0x20, nullptr, 0, selftest_page, 14, status < 8 || status == 255);
  }
  for (unsigned enumeration : {0, 1, 0x7fff, 0x8000, 0xffdf, 0xffe0, 0xffff}) {
    selftest_page[0] = enumeration >> 8;
    selftest_page[1] = (uint8_t)enumeration;
    bool supported = enumeration >= 0x8000 && enumeration <= 0xffdf;
    selftest_page[6] = selftest_page[7] = 0;
    field_check(0x1022, 0x20, nullptr, 0, selftest_page, 14, !enumeration || supported);
    for (unsigned byte : {6, 7, 12, 13}) {
      selftest_page[byte] = 1;
      field_check(0x1022, 0x20, nullptr, 0, selftest_page, 14, supported);
      selftest_page[byte] = 0;
    }
  }
  selftest_page[0] = selftest_page[1] = 0;
  request.allow_overflow = true;
  request.max_requests = 2;
  for (int fault : {-1, 0, 1, 4, 5}) {
    request.pid = reply.pid = 0x1022;
    request.cc = 0x20;
    reply.cc = 0x21;
    request.pd = nullptr;
    request.pdl = 0;
    assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
    uint8_t next_record[] = {254, 0xff, 0x80, 0, 0, 0};
    if (fault >= 0) next_record[fault] = fault ? 8 : 0;
    for (int page = 0; page < 2; ++page) {
      assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
      reply.ticket = selector_action.ticket;
      reply.response_type = page ? 0 : 3;
      reply.pd = page ? next_record : selftest_page;
      reply.pdl = page ? 6 : 8;
      assert(v51_tx_complete(&bus->tx, &reply, 100));
    }
    const auto *done = v51_tx_find(&bus->tx, ticket);
    assert(done->state == (fault < 0 ? V51_OK : V51_PROTOCOL));
    assert(done->length == (fault < 0 ? 14 : 0));
    if (fault < 0) {
      assert(!memcmp(request.result, selftest_page, 8));
      assert(!memcmp(request.result + 8, next_record, 6));
    }
    assert(v51_tx_release(&bus->tx, ticket, true));
  }
  // Three pages. A valid result code is 16-bit, and has no second PID prefix.
  request.max_requests = 3;
  for (bool supported : {false, true}) {
    selftest_page[0] = supported ? 0x80 : 0;
    selftest_page[1] = 0;
    uint8_t middle_result[] = {2, 4, 0, 0, 0, 0};
    uint8_t final_results[] = {3, 5, 0, 0, 0, 0, 4, 7, 0, 16, 0xff, 0xff};
    assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
    for (int page = 0; page < 3; ++page) {
      assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
      reply.ticket = selector_action.ticket;
      reply.response_type = page == 2 ? 0 : 3;
      reply.pd = page == 0 ? selftest_page : (page == 1 ? middle_result : final_results);
      reply.pdl = page == 0 ? 8 : (page == 1 ? 6 : 12);
      assert(v51_tx_complete(&bus->tx, &reply, 100));
    }
    const auto *done = v51_tx_find(&bus->tx, ticket);
    assert(done->state == (supported ? V51_OK : V51_PROTOCOL));
    assert(done->length == (supported ? 26 : 0));
    if (supported) {
      assert(!memcmp(request.result, selftest_page, 8));
      assert(!memcmp(request.result + 8, middle_result, 6));
      assert(!memcmp(request.result + 14, final_results, 12));
    }
    assert(v51_tx_release(&bus->tx, ticket, true));
  }
  request.allow_overflow = false;
  request.max_requests = 1;
  uint8_t lock_command[] = {0, 0, 255};
  for (unsigned pin : {0, 9999, 10000, 65535}) {
    lock_command[0] = pin >> 8;
    lock_command[1] = (uint8_t)pin;
    field_check(0x0641, 0x30, lock_command, 3, nullptr, 0, pin <= 9999);
  }
  uint8_t state_id = 0;
  rejected_selector(0x0642, &state_id, 1);
  for (uint8_t index : {1, 255}) {
    state_id = index;
    field_check(0x0642, 0x20, &state_id, 1, &index, 1, true);
  }
  uint8_t scene_data[9] = {};
  uint8_t scene_key[2] = {};
  for (unsigned scene : {0, 1, 256, 65534, 65535}) {
    scene_data[0] = scene_key[0] = scene >> 8;
    scene_data[1] = scene_key[1] = (uint8_t)scene;
    bool legal = scene != 0 && scene != 65535;
    field_check(0x1042, 0x30, scene_data, 9, nullptr, 0, legal);
    if (legal)
      field_check(0x1042, 0x20, scene_key, 2, scene_data, 9, true);
    else
      rejected_selector(0x1042, scene_key, 2);
  }
  scene_key[0] = 1;
  scene_key[1] = 2;
  for (int i = 0; i < 2; ++i) {
    memcpy(scene_data, scene_key, 2);
    scene_data[i] ^= 1;
    field_check(0x1042, 0x20, scene_key, 2, scene_data, 9, false);
  }
  memcpy(scene_data, scene_key, 2);
  for (int i = 2; i < 8; ++i) {
    scene_data[i] = 1;
    field_check(0x1042, 0x20, scene_key, 2, scene_data, 9, false);
    scene_data[i] = 0;
  }
  scene_data[7] = 1;
  for (uint8_t value : {0, 1, 2, 3, 4, 254, 255}) {
    scene_data[8] = value;
    field_check(0x1042, 0x30, scene_data, 9, nullptr, 0, value <= 1);
    field_check(0x1042, 0x20, scene_key, 2, scene_data, 9, value == 1 || value == 2);
    bool valid_mode = value <= 3 || value == 255;
    field_check(0x1043, 0x20, nullptr, 0, &value, 1, valid_mode);
    field_check(0x1043, 0x30, &value, 1, nullptr, 0, valid_mode);
  }
  request.cc = 0x20;
  request.pid = 0x0060;
  request.pdl = 0;
  request.pd = nullptr;
  uint8_t device[19]{};
  device[14] = device[15] = 255;
  reply.pid = request.pid;
  reply.cc = 0x21;
  reply.pdl = sizeof(device);
  reply.pd = device;
  for (int variant = 0; variant < 7; ++variant) {
    device[11] = variant > 1 ? 1 : 0;
    device[12] = variant == 4 ? 2 : 1;
    device[13] = 1;
    device[14] = variant == 0 || variant == 2 ? 255 : 0;
    device[15] = device[14] ? 255 : 1;
    device[16] = variant == 5 ? 255 : 0;
    device[17] = variant == 5 ? 241 : 0;
    assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
    assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
    reply.ticket = selector_action.ticket;
    assert(v51_tx_complete(&bus->tx, &reply, 100));
    const bool accepted = variant == 0 || variant == 3 || variant == 6;
    assert(v51_tx_find(&bus->tx, ticket)->state == (accepted ? V51_OK : V51_PROTOCOL));
    assert(v51_tx_release(&bus->tx, ticket, true));
  }
  request.cc = 0x30;
  request.pdl = 1;
  request.pid = 0x0201;
  request.pd = invalid;
  reply.pid = request.pid;
  reply.cc = 0x31;
  uint8_t values[9] = {};
  reply.pd = values;
  reply.pdl = sizeof(values);
  for (unsigned scenario = 0; scenario < 3; ++scenario) {
    request.sd = scenario == 1 ? 0xffff : 0;
    reply.sd = request.sd;
    invalid[0] = values[0] = scenario == 0 ? 255 : 1;
    for (unsigned field = 1; field <= 9; ++field) {
      if (field < 9) values[field] = 1;
      assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
      assert(v51_tx_take(&bus->tx, 100, 10000, &selector_action));
      reply.ticket = selector_action.ticket;
      assert(v51_tx_complete(&bus->tx, &reply, 100));
      const bool valid = scenario == 2 || field == 9;
      assert(v51_tx_find(&bus->tx, ticket)->state == (valid ? V51_OK : V51_PROTOCOL));
      assert(v51_tx_release(&bus->tx, ticket, true));
      if (field < 9) values[field] = 0;
    }
  }
  invalid[0] = 2;
  request.result = nullptr;
  request.result_capacity = 0;
  invalid[0] = 2;
  request.pid = 0x00b0;
  request.pd = invalid;
  request.pdl = 2;
  for (uint8_t first : {0, 65, 97, 48, 128}) {
    for (uint8_t second : {0, 90, 122, 64, 255}) {
      invalid[0] = first;
      invalid[1] = second;
      bool permitted = (!first && !second) ||
          ((first == 65 || first == 97) && (second == 90 || second == 122));
      assert(v51_tx_submit(&bus->tx, &request, 100, &ticket) == permitted);
      if (permitted) {
        assert(v51_tx_cancel(&bus->tx, ticket));
        assert(v51_tx_release(&bus->tx, ticket, false));
      }
    }
  }
  invalid[0] = 2;
  invalid[1] = 1;
  uint8_t stamp[] = {7, 211, 12, 31, 24, 59, 61};
  request.pid = 0x0603;
  request.pd = stamp;
  request.pdl = sizeof(stamp);
  assert(v51_tx_submit(&bus->tx, &request, 100, &ticket));
  assert(v51_tx_cancel(&bus->tx, ticket));
  assert(v51_tx_release(&bus->tx, ticket, false));
  const uint8_t outside[] = {0, 210, 13, 32, 25, 60, 62};
  for (size_t field = 0; field < sizeof(stamp); ++field) {
    auto saved = stamp[field];
    stamp[field] = outside[field];
    assert(!v51_tx_submit(&bus->tx, &request, 100, &ticket));
    stamp[field] = saved;
  }
  request.pd = invalid;
  request.pid = 0x00f0;
  request.pdl = 2;
  assert(!v51_tx_submit(&bus->tx, &request, 100, &ticket));
  invalid[1] = 0;
  auto *current = v54_pin_inventory(&inventory);
  assert(current);
  auto generation = current->generation;
  assert(!downstream.route(port, *current, generation, 2, request, 0, ticket));
  assert(downstream.route(port, *current, generation, 1, request, 0, ticket));
  struct Consumer {
    bool ready = false;
    bool publish(uint64_t, uint16_t endpoint, const v51_tx_slot_t &slot) {
      assert(endpoint == 1 && slot.state == V51_TIMEOUT);
      return ready;
    }
  } sink;
  assert(!downstream.collect_route(ticket, *current, generation, 1, sink));
  v51_tx_action_t action{};
  assert(!v51_tx_take(&bus->tx, request.deadline_us, 0, &action));
  assert(!downstream.collect_route(ticket, *current, generation, 1, sink));
  assert(bus->tx.slots[0].id == ticket);
  bus->tx.slots[0].quarantine = true;
  sink.ready = true;
  assert(!downstream.collect_route(ticket, *current, generation, 1, sink));
  auto reconcile = [](void *ctx, const v51_tx_slot_t &slot) {
    return slot.quarantine && slot.id == *static_cast<uint64_t *>(ctx);
  };
  uint64_t stale = ticket + 1;
  assert(!downstream.collect_route(ticket, *current, generation, 1, sink, reconcile, &stale));
  assert(downstream.collect_route(ticket, *current, generation, 1, sink, reconcile, &ticket));
  assert(!downstream.collect_route(ticket, *current, generation, 1, sink, reconcile, &ticket));
  assert(v54_unpin_inventory(&inventory, generation));
  assert(!v51_tx_find(&bus->tx, ticket));
  struct RoutedPoll {
    DMXControllerOwner *downstream;
    v54_pinned_t *inventory;
    dmx_port_t port;
    uint64_t id{};
    unsigned retired{};
    v51_tx_state_t terminal{V51_FREE};
  } poll{&downstream, &inventory, port};
  DMXStaticRdmEntity<1,2> sensor_binding;
  request.cc = 0x20;
  request.pdl = 0;
  request.pd = nullptr;
  request.result_capacity = 2;
  assert(sensor_binding.bind(bus, request, [](void *, const uint8_t *, size_t) { assert(false); },
      [](void *ctx, v51_tx_state_t state) { static_cast<RoutedPoll *>(ctx)->terminal = state; }, &poll));
  sensor_binding.bind_route(&poll,
      [](void *ctx, const v51_tx_request_t &q, uint8_t wanted, uint64_t &id) {
        auto &p = *static_cast<RoutedPoll *>(ctx);
        const auto *v = v54_pin_inventory(p.inventory);
        if (!v) return false;
        if (!p.downstream->route(p.port, *v, v->generation, 1, q, wanted, id)) {
          v54_unpin_inventory(p.inventory, v->generation);
          return false;
        }
        p.id = id;
        return true;
      },
      [](void *ctx) {
        auto &p = *static_cast<RoutedPoll *>(ctx);
        assert(!v51_tx_find(&p.downstream->state()->tx, p.id));
        assert(v54_unpin_inventory(p.inventory, p.inventory->view.generation));
        ++p.retired;
      });
  owner_clock = bus->tx.last_now;
  auto now = owner_clock;
  assert(sensor_binding.request(now, now + 100000));
  assert(inventory.pins == 1 && !sensor_binding.collect());
  assert(sensor_binding.cancel());
  assert(sensor_binding.collect() && poll.terminal == V51_CANCELLED);
  assert(!sensor_binding.collect() && poll.retired == 1 && !inventory.pins);
  esphome::sensor::Sensor diagnostic;
  address_probe.set_terminal_sensor(&diagnostic);
  address_probe.configure(request.uid, 0, 1000);
  assert(address_probe.bind(bus, 1000, 100));
  address_probe.service(now);
  assert(diagnostic.updates == 0);
  assert(!v51_tx_take(&bus->tx, now + 100000, 0, &action));
  address_probe.service(now + 100000);
  assert(diagnostic.updates == 1 && diagnostic.value == static_cast<float>(V51_TIMEOUT));
  address_probe.service(now + 100001);
  assert(diagnostic.updates == 1);
  DMXStaticController retry_controller;
  DMXRdmAddressSensor retry_sensor;
  esphome::sensor::Sensor retry_status;
  v51_tx_stats_t retry_stats{};
  retry_sensor.configure(downstream_uid, 0, 1000, 1);
  retry_sensor.set_terminal_sensor(&retry_status);
  retry_controller.configure(1, 1, 1000, 1000, 100, 100, 16);
  retry_controller.add(&retry_sensor);
  assert(retry_controller.set_transaction_stats(&retry_stats));
  assert(retry_controller.start(port));
  auto *retry_owner = retry_controller.owner()->state();
  retry_owner->generation = 1;
  retry_owner->entries[0].present = true;
  retry_owner->entries[0].uid = downstream_uid;
  retry_owner->entries[0].seen_generation = 1;
  retry_sensor.service(100);
  assert(v51_tx_take(&retry_owner->tx, 100, 1000, &action));
  const auto initial_ticket = action.ticket;
  v51_tx_reply_t loss{};
  loss.ticket = initial_ticket;
  loss.no_response = true;
  assert(v51_tx_complete(&retry_owner->tx, &loss, 100));
  assert(!v51_tx_take(&retry_owner->tx, 1099, 1000, &action));
  assert(v51_tx_take(&retry_owner->tx, 1100, 1000, &action));
  assert(!action.poll && action.ticket != initial_ticket);
  assert(!v51_tx_complete(&retry_owner->tx, &loss, 1100));
  loss.ticket = action.ticket;
  assert(v51_tx_complete(&retry_owner->tx, &loss, 1100));
  retry_sensor.service(1101);
  assert(retry_status.updates == 1 && retry_status.value == static_cast<float>(V51_TIMEOUT));
  assert(retry_stats.admitted == 1 && retry_stats.actions == 2 && retry_stats.retries == 1 &&
         retry_stats.no_response == 2 && retry_stats.terminal[V51_TIMEOUT] == 1);
  Product product;
  DMXUploadSession<Product> session(product);
  auto proof = [](void *, uint64_t epoch) { return epoch == 42; };
  assert(!session.init(41, 224, 1, proof));
  assert(session.init(42, 224, 1, proof));
  v53_manifest_t manifest{};
  manifest.size = 1;
  manifest.id = 6;
  auto concurrent = esphome::ota::make_ota_backend();
  assert(concurrent->begin(1) == esphome::ota::OTA_RESPONSE_OK);
  assert(!session.begin(5, 3, manifest, true) && product.reservations == 0);
  concurrent.reset();
  manifest.id = 7;
  assert(session.begin(5, 3, manifest, true));
  decltype(session)::Progress progress{};
  assert(!session.progress(41, 5, 7, 3, true, progress));
  assert(!session.progress(42, 4, 7, 3, true, progress));
  assert(!session.progress(42, 5, 7, 3, false, progress));
  assert(session.progress(42, 5, 7, 3, true, progress));
  assert(progress.state == V53_RECEIVING && progress.accepted == 0 && progress.total == 1);
  uint8_t pd[8] = {3, 0, 0, 0, 0, 1};
  uint16_t crc = ftc_packet_crc(pd, 6);
  pd[6] = crc >> 8;
  pd[7] = crc & 255;
  assert(!session.upload(42, 6, 7, pd, sizeof(pd), true));
  uint8_t cancellation[] = {3};
  assert(!session.dispatch_cancel(42, 5, 7, FTC_CANCEL, 0x30, cancellation, 1, false));
  assert(!session.dispatch_cancel(42, 6, 7, FTC_CANCEL, 0x30, cancellation, 1, true));
  assert(!session.dispatch_cancel(42, 5, 7, FTC_CANCEL, 0x30, cancellation, 0, true));
  assert(!session.cancel(42, 5, 7, 4));
  assert(!session.dispatch_upload(42, 5, 7, FTC_TRANSFER_UPLOAD, 0x20, pd, sizeof(pd), true));
  assert(!session.dispatch_upload(42, 5, 7, FTC_COMMIT, 0x30, pd, sizeof(pd), true));
  product.rx = &pd[5];
  assert(session.dispatch_upload(42, 5, 7, FTC_TRANSFER_UPLOAD, 0x30, pd, sizeof(pd), true));
  assert(pd[5] == 99 && esphome::ota::last_byte == 1);
  product.rx = nullptr;
  pd[5] = 1;
  assert(session.progress(42, 5, 7, 3, true, progress));
  assert(progress.accepted == 1);
  assert(session.verify(42, 5, 7, true));
  assert(!session.activate(42, 5, 7, false, true));
  assert(session.revoke(42, 5, 7, true));
  assert(esphome::ota::backend_writes == 1);
  manifest.id = 8;
  assert(session.begin(5, 3, manifest, true));
  assert(session.dispatch_cancel(42, 5, 8, FTC_CANCEL, 0x30, cancellation, 1, true));
  assert(!session.dispatch_cancel(42, 5, 8, FTC_CANCEL, 0x30, cancellation, 1, true));
  product.trusted = false;
  manifest.id = 9;
  assert(session.begin(5, 3, manifest, true));
  assert(!session.upload(42, 5, 9, pd, sizeof(pd), true));
  assert(esphome::ota::backend_writes == 1);
  product.trusted = true;
  manifest.id = 10;
  assert(session.begin(5, 3, manifest, true));
  assert(session.revoke(42, 5, 10, true));
  assert(!session.progress(42, 5, 10, 3, true, progress));
  {
    DMXUploadSession<Product> stopping(product);
    assert(stopping.init(42, 224, 1, proof));
    assert(stopping.begin(5, 3, manifest, true));
    assert(stopping.shutdown() && stopping.shutdown());
    v53_manifest_t next = manifest;
    ++next.id;
    assert(!stopping.begin(5, 3, next, true) && !esphome::ota::update_active);
  }
  auto reservations = product.reservations;
  product.durable = false;
  manifest.id = 11;
  assert(!session.begin(6, 3, manifest, true));
  assert(!session.progress(42, 5, 11, 3, true, progress));
  assert(!session.progress(42, 6, 11, 3, true, progress));
  assert(product.reservations == reservations + 1);
  product.durable = true;
  manifest.id = 12;
  assert(!session.begin(5, 3, manifest, true));
  assert(product.reservations == reservations + 1);

  assert(esphome::ota::reboot_holds == 1);
  // Distinct product instances simulate unrelated commissioned lifetimes.
  for (bool activate : {false, true}) {
    esphome::ota::update_active = false;  // simulates the reboot between independent products
    Product interrupted;
    DMXOTAProvider<Product> adapter(interrupted);
    auto hooks = adapter.ops();
    assert(hooks.authorize(hooks.ctx, &manifest));
    assert(hooks.begin(hooks.ctx, &manifest));
    interrupted.journal_ok = false;
    auto before = esphome::ota::reboot_holds;
    if (activate) {
      assert(hooks.write(hooks.ctx, 0, pd + 5, 1));
      assert(hooks.verify(hooks.ctx, &manifest));
      assert(!hooks.activate(hooks.ctx, &manifest));
    } else {
      assert(!hooks.abort(hooks.ctx));
    }
    esphome::ota::update_active = false;
    assert(esphome::ota::reboot_holds == before + 1);
  }
  DMXOTAProvider<Product> provider(product);
  auto ops = provider.ops();
  v53_manifest_t image{};
  image.size = 1;
  uint8_t data = 1;
  assert(ops.authorize(ops.ctx, &image));
  assert(ops.begin(ops.ctx, &image));
  assert(ops.write(ops.ctx, 0, &data, 1));
  assert(ops.verify(ops.ctx, &image));
  assert(ops.activate(ops.ctx, &image));
  assert(esphome::ota::update_active);
  esphome::ota::update_active = false;
  Product failed_activation;
  DMXUploadSession<Product> failed_session(failed_activation);
  assert(failed_session.init(42, 224, 1, proof));
  image.id = 1;
  assert(failed_session.begin(5, 3, image, true));
  assert(failed_session.dispatch_upload(42, 5, 1, FTC_TRANSFER_UPLOAD, 0x30, pd, sizeof(pd), true));
  assert(failed_session.verify(42, 5, 1, true));
  esphome::ota::end_result = 1;
  assert(!failed_session.activate(42, 5, 1, true, true));
  assert(esphome::ota::update_active && !failed_session.shutdown());
  esphome::ota::update_active = false;  // simulated reboot
  esphome::ota::fail_flash_begin = true;
  Product interrupted_flash;
  auto aborts = esphome::ota::backend_aborts;
  {
    DMXUploadSession<Product> abandoned(interrupted_flash);
    assert(abandoned.init(42, 224, 1, proof));
    assert(!abandoned.begin(5, 3, image, true));
    assert(!esphome::ota::update_active && esphome::ota::backend_aborts == aborts + 1);
    esphome::ota::fail_flash_begin = false;
    image.id = 2;
    assert(abandoned.begin(5, 3, image, true));
    aborts = esphome::ota::backend_aborts;
  }
  assert(esphome::ota::update_active && esphome::ota::backend_aborts == aborts + 1);
  auto blocked_ordinary_ota = esphome::ota::make_ota_backend();
  assert(blocked_ordinary_ota->begin(0) != esphome::ota::OTA_RESPONSE_OK);
  v52_interface_t configured{};
  assert(!dmx_network_manual_ipv4(0, 0xffffff00, configured));
  assert(!dmx_network_manual_ipv4(0xc0000201, 0xffff7f00, configured));
  assert(configured.get_mask == 0);
  assert(dmx_network_manual_ipv4(0xc0000201, 0xffffff00, configured));
  assert(configured.configured == 0xc0000201 && configured.configured_prefix == 24);
  assert(configured.get_mask == V52_PID_BIT(0x706));
  assert(!configured.current && !configured.dhcp);
  Wifi wifi;
  esphome::wifi::global_wifi_component = &wifi;
  DMXNetworkService service;
  service.configure(false, 1, 71, "STA", 1000);
  bool scheduled = false;
  auto schedule = [](void *ctx) { *static_cast<bool *>(ctx) = true; };
  assert(service.install(port, schedule, &scheduled) && wifi.listener == &service && wifi.samples == 2);
  assert(!service.install(port, schedule, &scheduled));
  v52_snapshot_t initial{};
  assert(registered_network.acquire(registered_network.ctx, &initial));
  assert(initial.count == 1 && initial.interfaces[0].current == 0x0a000001);
  registered_network.release(registered_network.ctx);
  static_assert(std::is_base_of_v<esphome::wifi::WiFiIPStateListener, DMXNetworkService>);
  auto link_changed = [&]() {
    assert(!scheduled);
    wifi.listener->on_ip_state({}, {}, {});
    assert(scheduled && !registered_network.acquire(registered_network.ctx, &initial));
  };
  auto run_refresh = [&]() {
    assert(scheduled);
    scheduled = false;
    service.refresh();
  };
  link_changed();
  // The IP event can precede the owner's disconnected state transition.
  wifi.connected = false;
  run_refresh();
  assert(registered_network.acquire(registered_network.ctx, &initial));
  assert(initial.interfaces[0].id == 1 && !(initial.interfaces[0].get_mask & V52_PID_BIT(0x705)));
  registered_network.release(registered_network.ctx);
  wifi.connected = true;
  current_address = 0;
  link_changed();
  run_refresh();
  assert(registered_network.acquire(registered_network.ctx, &initial));
  assert(!(initial.interfaces[0].get_mask & V52_PID_BIT(0x705)));
  registered_network.release(registered_network.ctx);
  current_address = 0x0200000a;
  link_changed();
  run_refresh();
  assert(registered_network.acquire(registered_network.ctx, &initial));
  assert(initial.interfaces[0].current == 0x0a000002);
  service.close();  // closing must not mutate bytes borrowed by the responder
  assert(initial.interfaces[0].current == 0x0a000002);
  registered_network.release(registered_network.ctx);
  auto samples = wifi.samples;
  wifi.listener->on_ip_state({}, {}, {});
  service.refresh();
  assert(!scheduled && wifi.samples == samples && !registered_network.acquire(registered_network.ctx, &initial));
  current_address = 0x0100000a;
  esphome::wifi::global_wifi_component = nullptr;
  service.refresh();
  assert(dmx_confirm_current(&wifi.link, 0x0a000001, 24));
  assert(!dmx_confirm_current(&wifi.link, 0x0a000002, 24));
  assert(!dmx_confirm_current(&wifi.link, 0x0a000001, 23));
  assert(!dmx_confirm_current(nullptr, 0x0a000001, 24));
  DMXNetworkSnapshot<1> cache;
  assert(dmx_publish_link(cache, wifi, 1, 1, {}, true, 1));
  change_after = 2;
  assert(!dmx_publish_link(cache, wifi, 1, 1, {}, true, 1));
  assert(change_after == 0);
  wifi.connected = false;
  assert(!dmx_publish_link(cache, wifi, 1, 1, {}, true, 1));
  wifi.connected = true;
  assert(!dmx_publish_link(cache, wifi, 1, 1, {}, true, 3));
  assert(dmx_publish_link(cache, wifi, 1, 1, {}, true, 1));
#endif
}
""")
    no_rollback = d / "no_rollback.cpp"
    no_rollback.write_text(source.read_text().split("int main()", 1)[0] + """
int main() {
  Product product;
  esphome::dmx::DMXOTAProvider<Product> provider(product);
  auto ops = provider.ops();
  v53_manifest_t image{};
  image.size = 10;
  assert(!ops.authorize(ops.ctx, &image));
  assert(!ops.begin(ops.ctx, &image));
  assert(product.reservations == 0);
}
""")
    for compiler in ["g++","clang++"]:
        for enabled in (False, True):
            flags = ["-D" + key for key in ["USE_WIFI","USE_DMX_WIFI_IP_EVENTS","USE_DMX_RDM_NETWORK","USE_SENSOR","USE_DMX_RDM_CONTROLLER","USE_ESP32","ESP_DMX_V51_SESSION","ESP_DMX_V51_OWNER","ESP_DMX_V52_NETWORK","ESP_DMX_V53_OTA","ESP_DMX_V54_ROUTE"]] if enabled else []
            includes = ["-I"+str(path) for path in [d,pkg/"tests/mocks",root/"tests/driver_semaphore_test_mocks",root/"tests",root/"src",dmx]]
            objects = []
            for module in ["v51/rdm_v51_responder", "v51/rdm_v51_cap_probe","v51/rdm_v51_shapes","v51/rdm_v51_wire","v51/rdm_v51_owner","v51/rdm_v51_discovery","v51/rdm_v51_transaction","v53/rdm_v53_transfer", "v54/rdm_v54_inventory"]:
                obj = d/(Path(module).name+".o")
                subprocess.run(["gcc" if compiler=="g++" else "clang",
                                "-ffunction-sections","-fsanitize=address,undefined","-c","src/rdm/"+module+".c","-o",obj],check=True)
                objects.append(obj)
            subprocess.run([compiler,"-std=c++20","-fsanitize=address,undefined","-no-pie","-Wl,--gc-sections",*includes,*flags,source,*(objects if enabled else []),"-o",d/"check"],check=True)
            subprocess.run([d/"check"],check=True)
            if enabled:
                subprocess.run([compiler,"-std=c++20","-fsanitize=address,undefined","-no-pie",*includes,
                                "-DESP_PLATFORM","-DUSE_ESP32","-DESP_DMX_V53_OTA",no_rollback,
                                "-o",d/"no_rollback"],check=True)
                subprocess.run([d/"no_rollback"],check=True)
            print(compiler, enabled, "PASS")
