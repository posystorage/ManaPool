"""Compile actual patched MSC functions with host adapters; test actual touch decoder."""
import importlib.util
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
from run_network_worker_test import run_network_worker
from run_ota_host_tests import compiler_environment, host_output, managed_component_file
from run_query_proxy_test import run_query_proxy

ROOT=Path(__file__).resolve().parents[1]
out = host_output("firmware-host")
spec=importlib.util.spec_from_file_location("patch_tinyusb",ROOT/"tools/patch_tinyusb.py")
patch=importlib.util.module_from_spec(spec);spec.loader.exec_module(patch)
upstream = managed_component_file("espressif__esp_tinyusb/tinyusb_msc.c")
patched=patch.patch_source(upstream.read_text(encoding="utf-8"))
try:
    patch.patch_source(upstream.read_text(encoding="utf-8")+"\n/* changed upstream */")
except ValueError:
    pass
else:
    raise AssertionError("Unreviewed dependency was accepted")
def extract(signature):
    start=patched.index(signature)
    return patched[start:patched.index("\n}\n",start)+3]
functions="\n".join(extract(sig) for sig in [
    "static esp_err_t msc_storage_mount_impl(",
    "static esp_err_t msc_storage_mount(",
    "static esp_err_t msc_storage_unmount_impl(",
    "static esp_err_t msc_storage_unmount(",
    "static inline esp_err_t msc_storage_read_sector(",
    "static inline esp_err_t msc_storage_write_sector(",
    "void msc_storage_mount_to_usb(",
    "bool tud_msc_test_unit_ready_cb(",
    "bool tud_msc_start_stop_cb(",
    "int32_t tud_msc_write10_cb(",
    "esp_err_t tinyusb_msc_set_storage_mount_point(",
])
source=out/"msc_host.c"
source.write_text((ROOT/"tests/msc_host.c.in").read_text(encoding="utf-8").replace("/* INSERT_ACTUAL_FUNCTIONS */",functions),
                  encoding="utf-8",newline="\n")
cl, env = compiler_environment()
exe=out/"msc_host.exe"
subprocess.run([str(cl),"/nologo","/std:c11","/utf-8","/W3",
    "/I"+str(ROOT/"components/touch_cst836u/include"),str(source),
    "/Fo"+str(out/"msc_host.obj"),"/Fe"+str(exe)],env=env,cwd=out,check=True)
subprocess.run([str(exe)],cwd=out,env=env,check=True)
print("PASS: source hash mismatch is rejected")


# Compile the actual panel recovery routine with a fake wire and lock recorder.
panel=(ROOT/"components/display_st7305/display_st7305.c").read_text(encoding="utf-8")
start=panel.index("esp_err_t st7305_reset_shared_panel(")
reset_function=panel[start:panel.index("\n}\n",start)+3]
start=panel.index("esp_err_t st7305_blank_for_restart(")
blank_function=panel[start:panel.index("\n}\n",start)+3]
usb_source=(ROOT/"components/usb_device/usb_device.c").read_text(encoding="utf-8")
start=usb_source.index("static bool vbus_attachment_requested(")
vbus_constant=usb_source[usb_source.index("enum { USB_VBUS_LOSS_GRACE_US"):start]
vbus_function=vbus_constant+usb_source[start:usb_source.index("\n}\n",start)+3]
hardware=out/"hardware_host.c"
hardware.write_text((ROOT/"tests/hardware_host.c.in").read_text(encoding="utf-8").replace(
    "/* INSERT_RESET_FUNCTION */",reset_function).replace(
    "/* INSERT_BLANK_FUNCTION */",blank_function).replace(
    "/* INSERT_VBUS_FUNCTION */",vbus_function),encoding="utf-8",newline="\n")
hardware_exe=out/"hardware_host.exe"
subprocess.run([str(cl),"/nologo","/std:c11","/utf-8","/W3",
    "/I"+str(ROOT/"components/board/include"),"/I"+str(ROOT/"components/i2c_bus/include"),
    "/I"+str(ROOT/"components/usb_device"),
    str(hardware),"/Fo"+str(out/"hardware_host.obj"),"/Fe"+str(hardware_exe)],
    env=env,cwd=out,check=True)
subprocess.run([str(hardware_exe)],cwd=out,env=env,check=True)

# All 33 externally usable GPIOs are named exactly once (BOOT is the left key).
import re
pins=(ROOT/"components/board/include/board_pins.h").read_text(encoding="utf-8")
assignments=[(name,int(number)) for name,number in re.findall(
    r"#define\s+(BOARD_\w+_GPIO)\s+GPIO_NUM_(\d+)",pins)]
expected=set(range(22))|set(range(38,49))
assert len(assignments)==33 and {n for _,n in assignments}==expected
assert len({n for _,n in assignments})==len(assignments)
assert dict(assignments)["BOARD_VBUS_ADC_GPIO"]==1
assert dict(assignments)["BOARD_BATTERY_ADC_GPIO"]==2
assert dict(assignments)["BOARD_CHARGER_STATUS_GPIO"]==18
assert dict(assignments)["BOARD_PANEL_RESET_GPIO"]==41
schematic_pins = {
    "BOARD_I2C_SDA_GPIO": 38, "BOARD_I2C_SCL_GPIO": 39, "BOARD_TOUCH_INT_GPIO": 17,
    "BOARD_SD_CLK_GPIO": 13, "BOARD_SD_D0_GPIO": 14, "BOARD_SD_CMD_GPIO": 21,
    "BOARD_SD_D1_GPIO": 9, "BOARD_SD_D2_GPIO": 10, "BOARD_SD_D3_GPIO": 15,
    "BOARD_SD_CD_GPIO": 16,
}
for signal, expected_gpio in schematic_pins.items():
    assert dict(assignments)[signal] == expected_gpio, signal
print("PASS: complete unique 33-GPIO hardware map")

# The actual provisioning file-store functions, with host FAT/MSC-lease adapters.
source=(ROOT/"components/network/network_store.c").read_text(encoding="utf-8")
source="\n".join(line for line in source.splitlines() if not line.startswith("#include"))
net=out/"network_host.c"
net.write_text((ROOT/"tests/network_host.c.in").read_text(encoding="utf-8").replace(
    "/* INSERT_STORE */",source),encoding="utf-8",newline="\n")
net_exe=out/"network_host.exe"
subprocess.run([str(cl),"/nologo","/std:c11","/utf-8","/O2","/W3",
    "/I"+str(ROOT/"components/network/include"),"/I"+str(ROOT/"components/display_st7305/include"),
    str(net),"/Fo"+str(out/"network_host.obj"),"/Fe"+str(net_exe)],env=env,cwd=out,check=True)
subprocess.run([str(net_exe)],cwd=out,check=True)

run_network_worker()
run_query_proxy()

# The actual panel refresh routine: failed copies must never become a delivered frame.
start=panel.index("static void count_late_te(")
refresh=panel[start:panel.index("static void refresh_task(",start)]
start=panel.index("/* The captured 2A")
windows=panel[start:panel.index("st7305_stats_t st7305_stats(",start)]
start=panel.index("static esp_err_t write_panel_ram(")
wire=panel[start:panel.index("static esp_err_t display_reset(",start)]
start=panel.index("esp_err_t st7305_submit_i1_regions(")
submit=panel[start:panel.index("esp_err_t st7305_blit_i1_region(",start)]
display_c=out/"display_host.c"
display_c.write_text((ROOT/"tests/display_host.c.in").read_text(encoding="utf-8").replace(
    "/* INSERT_WINDOWS */",windows).replace("/* INSERT_WIRE */",wire).replace(
    "/* INSERT_REFRESH */",refresh).replace("/* INSERT_SUBMIT */",submit),
    encoding="utf-8",newline="\n")
display_exe=out/"display_host.exe"
subprocess.run([str(cl),"/nologo","/std:c11","/utf-8","/W3",
                "/I"+str(ROOT/"components/display_st7305/include"),str(display_c),"/Fo"+str(out/"display_host.obj"),"/Fe"+str(display_exe)],
               env=env,cwd=out,check=True)
subprocess.run([str(display_exe)],cwd=out,check=True)


# Compile the actual ADC initializer: ADC1 must have one owner for both channels.
board=(ROOT/"components/board/board.c").read_text(encoding="utf-8")
start=board.index("static esp_err_t adc_init(")
adc_init=board[start:board.index("\n}\n",start)+3]
adc_c=out/"adc_host.c"
adc_c.write_text((ROOT/"tests/adc_host.c.in").read_text(encoding="utf-8").replace("/* INSERT_ADC_INIT */",adc_init),encoding="utf-8",newline="\n")
adc_exe=out/"adc_host.exe"
subprocess.run([str(cl),"/nologo","/std:c11","/utf-8","/W3",str(adc_c),"/Fo"+str(out/"adc_host.obj"),"/Fe"+str(adc_exe)],env=env,cwd=out,check=True)
subprocess.run([str(adc_exe)],cwd=out,check=True)

# Drive the actual configuration-volume startup and recovery with flash/NVS fault injection.
storage = ROOT / "components/device_storage"
storage_header = (storage / "include/device_storage.h").read_text(encoding="utf-8")
state_end = storage_header.index("} device_config_state_t;") + len("} device_config_state_t;")
state_start = storage_header.rindex("typedef enum", 0, state_end)
volume_source = (storage / "config_volume.c").read_text(encoding="utf-8")
volume_source = "\n".join(line for line in volume_source.splitlines() if not line.startswith("#include"))
volume_test = (ROOT / "tests/config_volume_host.c.in").read_text(encoding="utf-8")
volume_test = volume_test.replace("/* INSERT_CONFIG_STATE */", storage_header[state_start:state_end])
volume_test = volume_test.replace("/* INSERT_CONFIG_VOLUME */", volume_source)
volume_c = out / "config_volume_host.c"
volume_c.write_text(volume_test, encoding="utf-8", newline="\n")
volume_exe = out / "config_volume_host.exe"
subprocess.run([str(cl), "/nologo", "/std:c11", "/utf-8", "/W3", str(volume_c),
                "/Fo" + str(out / "config_volume_host.obj"), "/Fe" + str(volume_exe)],
               env=env, cwd=out, check=True)
subprocess.run([str(volume_exe)], cwd=out, check=True)
