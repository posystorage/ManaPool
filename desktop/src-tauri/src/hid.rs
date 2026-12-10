use serde::Serialize;

const VID: u16 = 0x303a;
const PID: u16 = 0x4004;
const USAGE_PAGE: u16 = 0xff31;

#[derive(Serialize)]
pub struct Device {
    path: String,
    serial: String,
    name: String,
}

#[cfg(windows)]
pub use windows::{discover, open, HidDevice};

#[cfg(not(windows))]
pub use portable::{discover, open, HidDevice};

#[cfg(not(windows))]
mod portable {
    use super::{Device, PID, USAGE_PAGE, VID};
    use hidapi::{DeviceInfo, HidApi};

    pub use hidapi::HidDevice;

    fn matches(info: &DeviceInfo) -> bool {
        info.vendor_id() == VID && info.product_id() == PID && info.usage_page() == USAGE_PAGE
    }

    pub fn discover() -> Result<Vec<Device>, String> {
        let api = HidApi::new().map_err(|_| "无法初始化 HID")?;
        Ok(api
            .device_list()
            .filter(|info| matches(info))
            .map(|info| Device {
                path: info.path().to_string_lossy().into(),
                serial: info.serial_number().unwrap_or("").into(),
                name: info.product_string().unwrap_or("ManaPool").into(),
            })
            .collect())
    }

    pub fn open(path: &str) -> Result<HidDevice, String> {
        let api = HidApi::new().map_err(|_| "HID_INIT")?;
        let info = api
            .device_list()
            .find(|info| info.path().to_string_lossy() == path && matches(info))
            .ok_or("设备已断开")?;
        api.open_path(info.path())
            .map_err(|_| "无法打开设备，请关闭其他管理程序".into())
    }
}

#[cfg(windows)]
mod windows {
    use super::{Device, PID, USAGE_PAGE, VID};
    use hidapi as _;
    use std::{
        ffi::{c_char, c_int, c_void, CString},
        fs::{File, OpenOptions},
        mem::{size_of, size_of_val},
        os::windows::{fs::OpenOptionsExt, io::AsRawHandle},
        ptr::{null, NonNull},
    };
    use windows_sys::Win32::{
        Devices::{
            DeviceAndDriverInstallation::{
                CM_Get_Device_Interface_ListW, CM_Get_Device_Interface_List_SizeW,
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT, CR_BUFFER_SMALL, CR_SUCCESS,
            },
            HumanInterfaceDevice::{
                HidD_FreePreparsedData, HidD_GetAttributes, HidD_GetPreparsedData,
                HidD_GetProductString, HidD_GetSerialNumberString, HidP_GetCaps,
                GUID_DEVINTERFACE_HID, HIDD_ATTRIBUTES, HIDP_CAPS, HIDP_STATUS_SUCCESS,
            },
        },
        Foundation::HANDLE,
    };

    fn matches_path(path: &str) -> bool {
        let Some((class, interface)) = path
            .strip_prefix(r"\\?\")
            .and_then(|path| path.split_once('#'))
        else {
            return false;
        };
        let Some((ids, instance)) = interface.split_once('#') else {
            return false;
        };
        let mut ids = ids.split('&');
        class.eq_ignore_ascii_case("hid")
            && ids.next().is_some_and(|id| id.eq_ignore_ascii_case("vid_303a"))
            && ids.next().is_some_and(|id| id.eq_ignore_ascii_case("pid_4004"))
            && !instance.is_empty()
            && !interface.contains(['\\', '/', '\0'])
    }

    fn interface_paths() -> Result<Vec<u16>, String> {
        let flags = CM_GET_DEVICE_INTERFACE_LIST_PRESENT;
        loop {
            let mut len = 0;
            let status = unsafe {
                CM_Get_Device_Interface_List_SizeW(&mut len, &GUID_DEVINTERFACE_HID, null(), flags)
            };
            if status != CR_SUCCESS || len == 0 {
                return Err("无法读取 Windows HID 接口列表".into());
            }
            let mut paths = vec![0; len as usize];
            let status = unsafe {
                CM_Get_Device_Interface_ListW(
                    &GUID_DEVINTERFACE_HID,
                    null(),
                    paths.as_mut_ptr(),
                    len,
                    flags,
                )
            };
            match status {
                CR_SUCCESS => return Ok(paths),
                CR_BUFFER_SMALL => continue, // An interface arrived between the two calls.
                _ => return Err("无法读取 Windows HID 接口列表".into()),
            }
        }
    }

    fn open_management_interface(path: &str) -> Option<File> {
        // Zero access allows metadata queries without taking a HID read/write handle.
        let file = OpenOptions::new().access_mode(0).open(path).ok()?;
        let handle = file.as_raw_handle();
        let mut attributes = HIDD_ATTRIBUTES {
            Size: size_of::<HIDD_ATTRIBUTES>() as u32,
            ..Default::default()
        };
        if !unsafe { HidD_GetAttributes(handle, &mut attributes) }
            || attributes.VendorID != VID
            || attributes.ProductID != PID
        {
            return None;
        }

        let mut preparsed = Default::default();
        if !unsafe { HidD_GetPreparsedData(handle, &mut preparsed) } {
            return None;
        }
        let mut caps = HIDP_CAPS::default();
        let status = unsafe { HidP_GetCaps(preparsed, &mut caps) };
        unsafe { HidD_FreePreparsedData(preparsed) };
        (status == HIDP_STATUS_SUCCESS && caps.UsagePage == USAGE_PAGE).then_some(file)
    }

    fn device_string(
        handle: HANDLE,
        get: unsafe extern "system" fn(HANDLE, *mut c_void, u32) -> bool,
    ) -> Option<String> {
        let mut buffer = [0u16; 128];
        let read = unsafe { get(handle, buffer.as_mut_ptr().cast(), size_of_val(&buffer) as u32) };
        let len = buffer.iter().position(|&c| c == 0)?;
        (read && len > 0).then(|| String::from_utf16_lossy(&buffer[..len]))
    }

    pub fn discover() -> Result<Vec<Device>, String> {
        let paths = interface_paths()?;
        let mut devices = Vec::new();
        for path in paths.split(|&c| c == 0).take_while(|path| !path.is_empty()) {
            let path = String::from_utf16_lossy(path);
            if !matches_path(&path) {
                continue;
            }
            if let Some(file) = open_management_interface(&path) {
                let handle = file.as_raw_handle();
                devices.push(Device {
                    path,
                    serial: device_string(handle, HidD_GetSerialNumberString).unwrap_or_default(),
                    name: device_string(handle, HidD_GetProductString)
                        .unwrap_or_else(|| "ManaPool".into()),
                });
            }
        }
        Ok(devices)
    }

    // The locked hidapi Windows C backend links these public HIDAPI functions.
    // Its Rust HidApi::new() enumerates every device even after disable_device_discovery().
    unsafe extern "C" {
        fn hid_open_path(path: *const c_char) -> *mut c_void;
        fn hid_close(device: *mut c_void);
        fn hid_write(device: *mut c_void, data: *const u8, len: usize) -> c_int;
        fn hid_read_timeout(device: *mut c_void, data: *mut u8, len: usize, ms: c_int) -> c_int;
    }

    pub struct HidDevice(NonNull<c_void>);

    impl HidDevice {
        pub fn write(&self, data: &[u8]) -> Result<usize, std::num::TryFromIntError> {
            let count = unsafe { hid_write(self.0.as_ptr(), data.as_ptr(), data.len()) };
            usize::try_from(count)
        }

        pub fn read_timeout(
            &self,
            data: &mut [u8],
            ms: i32,
        ) -> Result<usize, std::num::TryFromIntError> {
            let count =
                unsafe { hid_read_timeout(self.0.as_ptr(), data.as_mut_ptr(), data.len(), ms) };
            usize::try_from(count)
        }
    }

    impl Drop for HidDevice {
        fn drop(&mut self) {
            unsafe { hid_close(self.0.as_ptr()) };
        }
    }

    pub fn open(path: &str) -> Result<HidDevice, String> {
        if !matches_path(path) {
            return Err("设备已断开".into());
        }
        let _metadata = open_management_interface(path).ok_or("设备已断开")?;
        let path = CString::new(path).map_err(|_| "PATH_INVALID")?;
        let handle = unsafe { hid_open_path(path.as_ptr()) };
        NonNull::new(handle)
            .map(HidDevice)
            .ok_or_else(|| "无法打开设备，请关闭其他管理程序".into())
    }

    #[cfg(test)]
    #[test]
    fn filters_windows_hid_paths_before_opening() {
        assert!(matches_path(r"\\?\HID#VID_303A&PID_4004&MI_02#instance#{guid}"));
        assert!(matches_path(r"\\?\hid#vid_303a&pid_4004#instance#{guid}"));
        for path in [
            r"\\?\hid#vid_046d&pid_c077#mouse#{guid}",
            r"\\?\hid#vid_303a&pid_40040#instance#{guid}",
            r"\\?\hid#vid_303a&pid_1001#instance#{guid}",
            r"\\?\usb#vid_303a&pid_4004#instance#{guid}",
            r"\\?\hid#vid_303a&pid_4004#other\path",
            r"C:\hid#vid_303a&pid_4004#instance",
        ] {
            assert!(!matches_path(path), "{path}");
        }
    }
}
