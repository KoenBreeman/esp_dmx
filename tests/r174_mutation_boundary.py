"""Extend the existing durable product fixture at the owner reservation boundary."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path.cwd()
history = root.parent / "ESP-DMX_v5-next_r137_package" / "tests"
original = (history / "test_product.cpp").read_text()


def insert_before(source, anchor, text):
    if source.count(anchor) != 1:
        raise RuntimeError(f"Original fixture changed: {anchor}")
    return source.replace(anchor, text + anchor)


scenario = insert_before(original, "static unsigned executed;", """
static bool grant = true, revoke_at_reservation;
static unsigned cancelled_reservations;
""")
scenario = scenario.replace("*ticket=1;return true;", """
  *ticket=1;
  if(revoke_at_reservation)grant=false;
  return true;""")
scenario = scenario.replace(
    "static void end(void*,uint64_t,v52_owner_result_t){}",
    """static void end(void*,uint64_t ticket,v52_owner_result_t result){
  if(revoke_at_reservation){assert(ticket==1&&result==V52_OWNER_CANCELLED);++cancelled_reservations;}
}""",
)
scenario = scenario.replace(
    "assert(wire_pending&&t==1&&type==RDM_RESPONSE_TYPE_ACK&&n==0);wire_pending=false;return true;",
    """assert(wire_pending&&t==1);
  assert(revoke_at_reservation ? type==RDM_RESPONSE_TYPE_NACK_REASON&&n==2 :
                                 type==RDM_RESPONSE_TYPE_ACK&&n==0);
  wire_pending=false;return true;""",
)
scenario = insert_before(scenario, "  drop_on_commit=true;", """
  revoke_at_reservation=true;
  assert(owner.mutation()->service([](){return grant;})&&executed==1);
  assert(cancelled_reservations==1&&owner.mutation()->idle());
  assert(owner.inspect(r)==DMXJournalState::CLEAN&&r.generation==2);
  revoke_at_reservation=false;
  grant=true;
  assert(ops.reserve(ops.set_ctx,0x703,pd,5));
  wire_pending=true;ops.arm(ops.set_ctx,1);owner.mutation()->confirm_dispatch();
  puts("PASS revocation after owner reservation: cancellation, NACK and no mutation");
""").replace("RECOVERY_REQUIRED&&r.generation==2", "RECOVERY_REQUIRED&&r.generation==3")
scenario = insert_before(scenario, '\n  puts("PASS revoked queue token', """
  DMXNetworkProduct restarted;
  assert(restarted.open(1,"rdm_journal",42));
  assert(restarted.inspect(r)==DMXJournalState::RECOVERY_REQUIRED);
  auto proof=[](void*,const Store::Record &record){
    return record.generation==3&&record.token==1&&record.result==V52_OWNER_CANCELLED;
  };
  assert(!restarted.recover(2,1,proof,nullptr));
  assert(restarted.recover(3,1,proof,nullptr));
  assert(restarted.inspect(r)==DMXJournalState::CLEAN&&r.generation==3);
  v52_network_ops_t shutdown_ops{};
  shutdown_ops.acquire=acquire;shutdown_ops.release=release;
  shutdown_ops.get_mask=1|V52_PID_BIT(0x703);
  assert(restarted.prepare(0,a,shutdown_ops,100));
  assert(shutdown_ops.reserve(shutdown_ops.set_ctx,0x703,pd,5));
  wire_pending=true;shutdown_ops.arm(shutdown_ops.set_ctx,1);restarted.mutation()->confirm_dispatch();
  revoke_at_reservation=true; // fixture expects a deferred NACK
  auto commits_before_close=commits;
  restarted.mutation()->close();
  assert(!wire_pending&&executed==1&&commits==commits_before_close);
  assert(!shutdown_ops.reserve(shutdown_ops.set_ctx,0x703,pd,5));
  assert(!restarted.mutation()->production_binding(shutdown_ops));
  puts("PASS shutdown: cancel confirmed READY without owner or journal I/O and close admission");
""")

with tempfile.TemporaryDirectory() as temp:
    directory = Path(temp)
    (directory / "esp_dmx").symlink_to(root)
    (directory / "ESPHome_fork").symlink_to(root.parent / "ESPHome_fork_v5-next")
    (directory / "mocks").symlink_to(history / "mocks")
    (directory / "test_product.cpp").write_text(scenario)
    runner = directory / "run_product.sh"
    runner.write_bytes((history / runner.name).read_bytes())
    for cc, cxx in (("gcc", "g++"), ("clang", "clang++")):
        print(f"v5.2 mutation boundary: {cc}/{cxx}", flush=True)
        env = dict(os.environ, CC=cc, CXX=cxx, ASAN_OPTIONS="halt_on_error=1", UBSAN_OPTIONS="halt_on_error=1")
        subprocess.run(["bash", runner, directory], env=env, check=True)
