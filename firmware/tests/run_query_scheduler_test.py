"""Drive the real query scheduler with a deterministic RTOS and clock."""
from pathlib import Path
import subprocess

from run_ota_host_tests import compiler_environment, host_output

root = Path(__file__).resolve().parents[1]
out = host_output("query-scheduler")
source = (root / "components/management/query_service.c").read_text(encoding="utf-8")


def extract(signature):
    start = source.index(signature)
    return source[start:source.index("\n}\n", start) + 3]


slot = source[source.index("typedef struct\n"):source.index("static slot_t *s_slots;")]
scheduler = "\n".join(extract(name) for name in (
    "static const char *query_prerequisite(", "static const char *query_prerequisite_error(",
    "static void wake_query_worker(", "static void query_network_changed(", "static void query_time_synced(",
    "static void query_sync_network_clock(",
    "bool query_battery_sample_loaded(", "static void release_query(", "static void clear_query_report(", "static void store_query_report(",
    "static void apply_cache_deadline(",
    "static esp_err_t query_power_acquire(", "static void query_power_release(",
    "static cJSON *query_unstarted_report(", "static void query_power_failed(",
    "static void execute_query_job(",
    "static TickType_t query_wait_ticks(", "static const char *pending_query_wait(",
    "static bool expire_pending_queries(", "static int select_automatic_query(", "static void worker(",
    "void query_set_home_priority(", "void query_set_low_battery(", "bool query_schedule_capture(",
    "cJSON *query_result(", "bool query_card_for_account(", "void query_card(", "void query_activated(",
    "void query_offline_activation_finish(", "void query_auth_replaced("))
template = (root / "tests/query_scheduler_host.c.in").read_text(encoding="utf-8")
first_wifi = (root / "tests/first_wifi_query_host.c.in").read_text(encoding="utf-8")
generated = out / "query_scheduler.c"
exe = out / "query_scheduler.exe"
generated.write_text(template.replace("/* INSERT_SLOT */", slot).replace("/* INSERT_QUERY_SCHEDULER */", scheduler)
                     .replace("/* INSERT_FIRST_WIFI_CASES */", first_wifi),
                     encoding="utf-8")
cl, env = compiler_environment()
subprocess.run([str(cl), "/nologo", "/W3", "/std:c11", "/UNDEBUG",
                f"/I{root / 'components/card_layout/include'}", f"/I{root.parent / 'shared/render'}",
                str(generated), f"/Fe:{exe}"], cwd=out, env=env, check=True)
subprocess.run([str(exe)], cwd=out, env=env, check=True)
