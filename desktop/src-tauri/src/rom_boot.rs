#[tauri::command]
pub async fn rom_boot_devices() -> Result<Vec<String>, String> {
    #[cfg(windows)]
    {
        tauri::async_runtime::spawn_blocking(windows::ports)
            .await
            .map_err(|_| "BOOT_ENUM_TASK_FAILED".to_string())?
    }
    #[cfg(not(windows))]
    Ok(Vec::new())
}

#[cfg(windows)]
mod windows {
    use std::{mem::size_of_val, ptr::{null, null_mut}};
    use windows_sys::Win32::{
        Devices::DeviceAndDriverInstallation::{
            SetupDiDestroyDeviceInfoList, SetupDiEnumDeviceInfo, SetupDiGetClassDevsW,
            SetupDiGetDeviceRegistryPropertyW, SetupDiOpenDevRegKey, DICS_FLAG_GLOBAL, DIGCF_PRESENT,
            DIREG_DEV, GUID_DEVCLASS_PORTS, HDEVINFO, SPDRP_HARDWAREID, SP_DEVINFO_DATA,
        },
        Foundation::{GetLastError, ERROR_NO_MORE_ITEMS, INVALID_HANDLE_VALUE},
        System::Registry::{RegCloseKey, RegGetValueW, KEY_QUERY_VALUE, RRF_RT_REG_SZ},
    };

    struct PresentPorts(HDEVINFO);

    impl Drop for PresentPorts {
        fn drop(&mut self) {
            unsafe { SetupDiDestroyDeviceInfoList(self.0) };
        }
    }

    fn has_download_interface(ids: &[u16]) -> bool {
        ids.split(|&c| c == 0).take_while(|id| !id.is_empty()).any(|id| {
            let id = String::from_utf16_lossy(id).to_ascii_uppercase();
            let mut fields = id.split('&');
            fields.next() == Some(r"USB\VID_303A") && fields.next() == Some("PID_1001")
        })
    }

    fn port_name(devices: HDEVINFO, info: &SP_DEVINFO_DATA) -> Option<String> {
        let key = unsafe { SetupDiOpenDevRegKey(devices, info, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_QUERY_VALUE) };
        if key == INVALID_HANDLE_VALUE {
            return None;
        }
        let mut name = [0u16; 32];
        let mut size = size_of_val(&name) as u32;
        let result = unsafe {
            let result = RegGetValueW(
                key, null(), windows_sys::w!("PortName"), RRF_RT_REG_SZ, null_mut(),
                name.as_mut_ptr().cast(), &mut size,
            );
            RegCloseKey(key);
            result
        };
        if result != 0 {
            return None;
        }
        let end = name.iter().position(|&c| c == 0)?;
        let name = String::from_utf16(&name[..end]).ok()?.to_ascii_uppercase();
        let suffix = name.strip_prefix("COM")?;
        suffix.parse::<u32>().ok().filter(|number| *number > 0)?;
        Some(name)
    }

    pub fn ports() -> Result<Vec<String>, String> {
        let devices = unsafe { SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS, null(), null_mut(), DIGCF_PRESENT) };
        if devices == INVALID_HANDLE_VALUE as isize {
            return Err("BOOT_ENUM_FAILED".into());
        }
        let devices = PresentPorts(devices);
        let mut ports = Vec::new();
        for index in 0.. {
            let mut info = SP_DEVINFO_DATA::default();
            info.cbSize = size_of_val(&info) as u32;
            if unsafe { SetupDiEnumDeviceInfo(devices.0, index, &mut info) } == 0 {
                if unsafe { GetLastError() } == ERROR_NO_MORE_ITEMS {
                    break;
                }
                return Err("BOOT_ENUM_FAILED".into());
            }
            let mut ids = [0u16; 512];
            let read = unsafe {
                SetupDiGetDeviceRegistryPropertyW(
                    devices.0, &info, SPDRP_HARDWAREID, null_mut(), ids.as_mut_ptr().cast(),
                    size_of_val(&ids) as u32, null_mut(),
                )
            };
            if read != 0 && has_download_interface(&ids) {
                if let Some(port) = port_name(devices.0, &info) {
                    ports.push(port);
                }
            }
        }
        ports.sort_unstable();
        ports.dedup();
        Ok(ports)
    }

    #[cfg(test)]
    #[test]
    fn identifies_only_native_espressif_serial_jtag() {
        let ids = |s: &str| s.encode_utf16().collect::<Vec<_>>();
        assert!(has_download_interface(&ids("USB\\VID_303a&PID_1001&MI_00\0\0")));
        assert!(!has_download_interface(&ids("USB\\VID_303a&PID_4004&MI_00\0\0")));
        assert!(!has_download_interface(&ids("USB\\VID_303a&PID_10010\0\0")));
    }
}
