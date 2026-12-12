// Keep the exact device/transport code separate from the sentence shown to the user.
// The suffix of a firmware stage (e.g. WRITE:ESP_FAIL) is an ESP-IDF error name.
export const otaReasons: Record<string, string> = {
  // 升级前的设备检查
  QUIESCE_POWER: '设备电压过低或无法读取电压，请充电或检查供电',
  QUIESCE_PORTAL: '设备正在热点配网，请退出配网后重试',
  QUIESCE_WIFI_CONNECT: '设备正在连接 Wi-Fi，请等待连接完成',
  QUIESCE_WIFI_SAVE: 'Wi-Fi 设置尚未保存，请先在配网页重试保存',
  'QUIESCE_QUERY:ESP_FAIL': '设备未能保存额度缓存，请检查设备存储',
  'QUIESCE_QUERY:ESP_ERR_TIMEOUT': '等待额度查询结束超时，请稍后重试',
  QUIESCE_QUERY: '设备无法暂停额度查询，请稍后重试',
  QUIESCE_AUDIO: '设备无法暂停音频播放，请稍后重试',
  'QUIESCE_CONFIG:ESP_ERR_TIMEOUT': '设备配置存储正忙，请稍后重试',
  QUIESCE_CONFIG: '设备配置存储不可用，请检查设备存储状态',
  QUIESCE: '设备未能暂停后台任务，请稍后重试',
  LOCAL_SELF_TEST_REQUIRED: '设备尚未通过启动自检，请检查设备状态',
  PHYSICAL_WINDOW_REQUIRED: '设备尚未允许升级，请在设备上确认',
  UNSAFE_TARGET_OR_BASELINE: '备用固件分区不可用，请核对设备和固件版本',
  IMAGE_SIZE_OR_PENDING_VERIFY: '固件过大或设备仍在自检，请核对升级包和设备状态',
  OTA_ENTROPY_EXHAUSTED: '设备无法创建升级会话，请重启设备后重试',
  OTA_NO_MEMORY: '设备可用内存不足，请重启设备后重试',
  OTA_UNAVAILABLE: '设备升级服务不可用，请重启设备后重试',
  OTA_BUSY: '设备正忙，请稍后重试',
  OTA_BUSY_OR_STATE: '设备正在处理其他操作，请稍后重试',
  OTA_ALREADY_ACTIVE: '已有升级任务正在进行，请等待完成',
  OTA_DEVICE_REQUIRED: '请先连接要升级的设备',
  DEVICE_ID_MISMATCH: '连接的设备已更换，请重新选择目标设备',

  // 文件、签名与兼容性
  OTA_PACKAGE_HEADER: '文件缺少升级包头或格式不正确，请选择发布页的 app.bin',
  OTA_VERSION: '固件版本号无效，请重新下载 app.bin',
  OTA_IMAGE_SIZE: '固件大小不符合要求，请检查 app.bin 是否完整',
  OTA_DIGEST_FORMAT: '升级包校验信息无效，请重新下载 app.bin',
  OTA_IMAGE_SHA256: '固件校验失败，请重新下载 app.bin',
  OTA_APP_IMAGE_REQUIRED: '文件不是适用的 ESP32-S3 固件，请选择正确的 app.bin',
  OTA_APP_DESCRIPTION: '固件名称或版本不匹配，请重新下载 app.bin',
  OTA_SEGMENT_HEADER: '固件分段信息损坏，请重新下载 app.bin',
  OTA_SEGMENT_SIZE: '固件分段长度异常，请重新下载 app.bin',
  OTA_IMAGE_LENGTH_OR_CHECKSUM: '固件不完整或校验失败，请重新下载 app.bin',
  OTA_APPENDED_HASH: '固件内部校验失败，请重新下载 app.bin',
  SIGNED_RELEASE_REQUIRED: '设备要求签名固件，请选择发布页的 app.bin',
  OTA_SIGNING_KEY_UNCONFIGURED: '设备没有可用的签名公钥，请核对初始化版本',
  OTA_SIGNING_KEY_MISMATCH: '升级包的签名公钥与设备不匹配，请核对发布来源',
  OTA_SIGNATURE_INVALID: '升级包签名校验失败，请重新下载 app.bin',
  MANIFEST_BASELINE_OR_FORMAT: '升级包格式或版本与设备不匹配，请核对发布版本',
  IMAGE_HEADER_OR_VERSION: '固件头或版本号不匹配，请重新下载 app.bin',
  APP_DESCRIPTION_MISMATCH: '写入的固件名称或版本不匹配，请核对升级包',

  // USB 通信
  USB_DISCONNECTED: 'USB 连接已断开，请重新插紧数据线',
  JSON_INVALID: '无法生成 USB 请求，请重新连接设备',
  HID_INIT: '无法启动 USB 通信，请重新连接设备',
  PATH_INVALID: 'USB 设备路径已失效，请重新连接设备',
  HID_TASK_FAILED: 'USB 通信任务中断，请重新连接设备',
  HID_READ_FAILED: 'USB 读取失败，请检查数据线和接口',
  HID_WRITE_FAILED: 'USB 发送失败，请检查数据线和接口',
  HID_SHORT_WRITE: 'USB 数据发送不完整，请更换数据线或接口',
  HID_ACK_TIMEOUT: 'USB 通信超时，请检查数据线和设备连接',
  HID_ACK_INVALID: 'USB 确认信息异常，请重新连接设备',
  HID_REPORT_INVALID: 'USB 数据格式异常，请重新连接设备',
  HID_SEQUENCE_INVALID: 'USB 数据顺序异常，请重新连接设备',
  HID_CRC_INVALID: 'USB 数据校验失败，请更换数据线或接口',
  HID_RESPONSE_INVALID: 'USB 响应异常，请重新连接设备',
  DEVICE_TIMEOUT: '等待 USB 设备响应超时，请检查连接',
  OTA_USB_REQUIRED: '当前操作需要 USB 连接，请接入数据线',
  OTA_USB_TASK: 'USB 传输中断，请重新连接设备',
  OTA_USB_STREAM_MODE: 'USB 传输模式不匹配，请重新连接设备',
  OTA_USB_BLOCK_REJECTED: '设备拒绝接收 USB 数据，请重新连接设备',
  OTA_USB_SESSION_OR_OWNER: 'USB 升级连接已变更，请重新开始升级',
  OTA_USB_BLOCK_POSITION: 'USB 数据位置不匹配，请重新开始升级',
  OTA_USB_BLOCK_SEQUENCE: 'USB 数据缺失或顺序错误，请检查数据线',
  OTA_USB_BLOCK_CRC32: 'USB 数据校验失败，请检查数据线或更换接口',
  OTA_USB_BLOCK_BUSY: '设备写入正忙，请稍后重试',
  OTA_USB_FLASH_WRITE: '设备写入固件失败，请检查供电和设备存储',
  OTA_USB_FLASH_TIMEOUT: '设备写入固件超时，请检查供电和设备存储',
  OTA_USB_BLOCK_END_FORMAT: 'USB 数据结束标记异常，请重新连接设备',
  OTA_USB_WRITE: 'USB 发送固件失败，请检查数据线和接口',
  OTA_USB_SHORT_WRITE: 'USB 固件数据发送不完整，请更换数据线或接口',
  OTA_USB_READ: 'USB 读取确认信息失败，请检查数据线和接口',
  OTA_USB_RESULT_TIMEOUT: '等待 USB 写入确认超时，请检查数据线和接口',
  OTA_USB_RESULT_FORMAT: 'USB 写入确认格式异常，请重新连接设备',
  OTA_USB_RESULT_OFFSET: 'USB 写入位置不匹配，请重新开始升级',
  OTA_USB_RESULT_CODE: '设备返回未知的 USB 写入结果，请重新连接设备',

  // 局域网通信
  LAN_OFFLINE: '局域网连接失败，请检查设备 Wi-Fi 和电脑网络',
  LAN_REQUEST_BODY_TIMEOUT: '局域网传输超时，请检查 Wi-Fi 信号',
  LAN_UNCERTAIN_RESULT_READ_REVISION_BEFORE_RETRY: '局域网通信中断，请恢复连接后检查升级结果',
  LAN_AUTHENTICATION: '局域网身份验证失败，请检查设备配对',
  LAN_PAIRING: '局域网配对无效，请通过 USB 重新配对',
  LAN_KEY: '局域网管理密钥不可用，请通过 USB 重新配对',
  HEX: '局域网连接信息损坏，请通过 USB 重新配对',
  VAULT_ID: '局域网配对标识无效，请通过 USB 重新配对',
  VAULT_NOT_FOUND_OR_LOCKED: '无法读取本机配对信息，请检查凭据库或通过 USB 重新配对',
  VAULT_LOCKED: '本机凭据库已锁定，请解锁后重试',
  VAULT_UNAVAILABLE: '本机凭据库不可用，请检查系统凭据管理器',
  VAULT_FORMAT: '本机配对信息格式异常，请通过 USB 重新配对',
  VAULT_CHUNK: '本机配对信息不完整，请通过 USB 重新配对',
  VAULT_INTEGRITY: '本机配对信息校验失败，请通过 USB 重新配对',
  LAN_BOOT: '局域网设备启动信息不完整，请重新连接设备',
  LAN_COUNTER: '局域网请求序号异常，请重新连接设备',
  LAN_REJECTED_RECONNECT_REQUIRED: '设备拒绝了局域网请求，请重新连接设备',
  LAN_DEVICE_ID: '局域网设备标识不匹配，请重新选择设备',
  LAN_ENVELOPE: '局域网加密消息异常，请重新连接设备',
  LAN_RESPONSE: '局域网响应异常，请检查网络连接',
  LAN_RESPONSE_LIMIT: '局域网响应过大，请核对固件版本',
  LAN_JSON: '无法解析局域网消息，请重新连接设备',
  LAN_CLIENT: '无法建立局域网连接，请检查电脑网络',
  LAN_IPV4_PRIVATE_ONLY: '设备地址无效，请填写局域网 IPv4 地址',
  LAN_TASK: '局域网通信任务中断，请重新连接设备',
  LAN_BUSY: '局域网通信正忙，请稍后重试',
  LAN_DISCOVERY: '未能发现局域网设备，请检查网络连接',
  LAN_PATH: '局域网设备地址无效，请重新选择设备',
  OTA_LAN_REQUIRED: '当前操作需要局域网连接，请先连接设备 Wi-Fi',
  OTA_LAN_ADDRESS: '局域网设备地址无效，请重新连接设备',
  OTA_LAN_TASK: '局域网固件传输中断，请检查网络连接',
  OTA_LAN_BINARY_MODE: '局域网传输模式不匹配，请重新连接设备',
  OTA_LAN_BINARY_UNAVAILABLE: '当前固件不支持此 Wi-Fi 传输方式，请改用 USB',
  CHUNK_CRC32_MISMATCH: '局域网数据校验失败，请检查 Wi-Fi 信号',

  // 写入、校验与启动
  BEGIN: '设备无法开始写入，请检查供电和设备存储',
  WRITE: '设备写入固件失败，请检查供电和设备存储',
  END: '设备未能完成固件校验，请重新下载 app.bin',
  EXACT_IMAGE_LENGTH: '写入的固件不完整或校验失败，请重新下载 app.bin',
  SET_BOOT: '设备无法切换到新固件，请检查供电和设备存储',
  HASH_INIT: '设备无法开始固件校验，请稍后重试',
  HASH_UPDATE: '设备校验固件时出错，请重新传输',
  HASH_FINISH: '设备无法完成固件校验，请重新传输',
  IMAGE_SHA256_MISMATCH: '写入的固件校验不一致，请重新下载 app.bin',
  NEW_IMAGE_ROLLED_BACK: '新固件未通过启动自检，已回滚到原版本',
  INACTIVITY_TIMEOUT: '设备长时间未收到升级数据，请检查连接',

  // 会话与传输协议
  OTA_SESSION_OR_SOURCE: '升级连接或会话已变更，请重新连接原设备',
  OTA_LEASE: '本次升级已过期，请重新选择升级包',
  OTA_LOCK: '上位机无法读取升级状态，请重启上位机',
  OTA_TASK: '上位机升级任务中断，请重新连接设备',
  OTA_SESSION_FORMAT: '升级会话信息无效，请重新连接设备',
  OTA_REQUEST_ID_CONFLICT: '升级请求与已有任务冲突，请等待当前任务结束',
  OTA_COMMAND: '上位机不支持此升级命令，请核对软件版本',
  UNKNOWN_OPERATION: '设备不支持此操作，请核对固件版本',
  OTA_STATUS_INVALID: '设备返回的升级状态无效，请重新连接设备',
  OTA_INCOMPLETE_OR_BUSY: '固件尚未写完，请检查连接',
  OTA_READY_CONFIRMATION_REQUIRED: '设备尚未确认可以启动新固件，请检查升级状态',
  OTA_CANNOT_CANCEL: '设备当前无法取消升级，请等待升级结果',
  OTA_UNEXPECTED_COMMIT: '设备写入进度异常，请重新开始升级',
  OTA_CHUNK_SIZE: '传输块大小不匹配，请核对固件版本',
  OTA_CHUNK_INVALID: '固件数据块不完整，请重新选择升级包',
  OTA_OFFSET: '上位机读取固件的位置异常，请重新选择升级包',
  OTA_OFFSET_ALIGNMENT: '传输位置未对齐，请重新开始升级',
  OTA_OFFSET_INVALID: '设备返回的写入位置无效，请重新开始升级',
  OTA_OFFSET_REGRESSION: '设备写入进度回退，请重新开始升级',
  OTA_ACCEPTED_OFFSET_INVALID: '设备接收进度异常，请重新开始升级',
  CHUNK_OFFSET_OR_LENGTH: '固件数据位置或长度不匹配，请重新开始升级',
  CHUNK_FORMAT: '固件数据格式异常，请核对固件版本',
  CHUNK_HEX: '固件数据无法解析，请重新传输',
  CHUNK_SHA256_MISMATCH: '固件数据块校验失败，请检查连接',
  MESSAGE_LIMIT: '升级消息过大，请核对固件版本',
  MESSAGE_TOO_LARGE: '升级请求过大，请核对固件版本',
  RESPONSE_TOO_LARGE: '设备响应过大，请核对固件版本',
  JSON: '无法解析升级消息，请重新连接设备',
};

export const compatibilityFields = {
  product: '产品名称', board_id: '主板型号', target: '芯片型号', ota_protocol: '升级协议',
  baseline_id: '固件基线', layout_id: '分区布局', config_schema: '配置格式', resource_sha256: '共享资源',
};

const packageFields: Record<string, string> = {
  ...compatibilityFields, schema: '清单格式', version: '版本号', signature_algorithm: '签名算法', sha256: '固件校验值',
};

export function otaErrorMessage(error: unknown): string {
  const value = error instanceof Error ? error.message : String(error ?? '');
  const code = value.trim();
  if (code === '请先连接 HID 或已配对的局域网设备') return '请通过 USB 或已配对的 Wi-Fi 连接设备。';
  if (code === '无法初始化 HID') return '无法启动 USB 通信，请重新连接设备。';
  if (code === '无法读取 Windows HID 接口列表') return '无法读取 Windows USB 设备列表，请重新连接设备。';
  if (code === '设备响应不是有效 JSON') return 'USB 设备响应异常，请重新连接。';
  if (code === '设备已断开') return 'USB 设备已断开，请重新连接。';
  if (code === '无法打开设备，请关闭其他管理程序') return '无法打开 USB 设备，请关闭占用设备的程序。';
  if (!/^[A-Z][A-Za-z0-9_]*(?::[A-Za-z0-9_-]+)*$/.test(code)) {
    if (/[\u3400-\u9fff]/.test(code)) return /[。！？]$|\n错误码：/.test(code) ? code : code + '。';
    return '未收到有效的升级响应，请检查设备连接。';
  }
  const stage = code.split(':')[0];
  const field = /^OTA_(?:MANIFEST|PACKAGE)_(\w+)$/.exec(stage)?.[1];
  const reason = Object.hasOwn(otaReasons, code) ? otaReasons[code] :
    Object.hasOwn(otaReasons, stage) ? otaReasons[stage] :
    field && Object.hasOwn(packageFields, field) ? `升级包的${packageFields[field]}无效，请核对发布版本` :
    field ? '升级包信息无效，请重新下载 app.bin' :
    code.startsWith('HID_') || code.startsWith('OTA_USB_') ? 'USB 通信异常，请检查数据线和接口' :
    code.startsWith('LAN_') || code.startsWith('OTA_LAN_') ? '局域网通信异常，请检查网络连接' :
    '设备返回了未知错误，请记录错误码';
  return `${reason}。\n错误码：${code}`;
}

export function otaFailure(error: unknown, operation = '升级'): string {
  const cause = error instanceof Error && error.cause !== undefined ? error.cause : error;
  const message = otaErrorMessage(cause);
  if (message === '升级已取消。' || message === '取消结果待确认，请重新连接设备。') return message;
  return `${operation}失败：${message}`;
}
