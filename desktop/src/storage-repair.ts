import { request, transientDeviceReadError } from "./transport";

type RepairStatus = { job: number; state: "idle" | "running" | "succeeded" | "failed" };
type StorageStatus = {
  device_id: string;
  capabilities?: { storage_repair_job?: boolean };
  storage_ready: boolean;
  storage_state?: string;
};
type RepairHooks = {
  current: () => boolean;
  confirm: (text: string) => Promise<string | null>;
  starting: () => void;
  progress: (text: string) => void;
};

export async function repairStorage(path: string, h: RepairHooks): Promise<void> {
  if (!path || path.startsWith("lan://")) throw Error("请通过 USB 连接要恢复的设备");
  const checkConnection = () => {
    if (!h.current()) throw Error("设备连接已变化，请重新读取存储状态");
  };
  const storage: StorageStatus = await request(path, { op: "status" });
  checkConnection();
  if (!storage.capabilities?.storage_repair_job) {
    if (storage.storage_ready) {
      h.progress("配置卷已就绪");
      return;
    }
    throw Error("请先升级设备固件，再使用后台配置卷恢复");
  }
  const readStatus = async (): Promise<RepairStatus> => {
    checkConnection();
    const status = await request(path, { op: "storage.repair.status" });
    checkConnection();
    return status;
  };
  let status = await readStatus();
  let job = status.job;
  if (status.state !== "running") {
    if (storage.storage_ready) {
      h.progress("配置卷已就绪");
      return;
    }
    const rebuild = storage.storage_state === "recovery_required";
    if (storage.storage_state === "initialization_pending") {
      throw Error("配置卷初始化未完成，请重启设备重试");
    }
    const explanation = rebuild ? "重建损坏的配置卷会清除卷内数据。" : "初始化仅支持空白配置卷。";
    const confirmation = await h.confirm(`${explanation}请输入设备编号确认：${storage.device_id}`);
    if (confirmation === null) return;
    checkConnection();
    if (confirmation !== storage.device_id) throw Error("设备编号不匹配");

    do { job = crypto.getRandomValues(new Uint32Array(1))[0]!; }
    while (job === 0 || job === status.job);
    h.starting();
    try {
      status = await request(path, { op: "storage.repair.start", mode: rebuild ? "rebuild" : "initialize", confirmation, job });
    } catch (error) {
      if (!transientDeviceReadError(error)) throw error;
      // The start response can be lost after the worker is queued. Inspect the
      // job without sending another destructive request.
      status = await readStatus();
      if (status.job !== job) throw error;
    }
  } else {
    h.starting();
  }

  h.progress("设备正在后台恢复配置卷。请保持供电和 USB 连接。");
  const deadline = Date.now() + 20 * 60 * 1000;
  for (;;) {
    checkConnection();
    if (status.job !== job) throw Error("设备上的恢复任务已变化，请重新读取存储状态");
    if (status.state === "succeeded") {
      h.progress("内部配置卷已建立。请按 EN 重启并重新检查启动状态。");
      return;
    }
    if (status.state === "failed") throw Error("配置卷恢复失败，请读取设备状态");
    if (status.state !== "running" || Date.now() >= deadline) {
      throw Error("未能确认恢复结果，请重新读取设备状态");
    }
    await new Promise(resolve => setTimeout(resolve, 1000));
    try {
      status = await readStatus();
    } catch (error) {
      if (!transientDeviceReadError(error)) throw error;
    }
  }
}
