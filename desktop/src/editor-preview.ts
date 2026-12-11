export type PixelFrame = {
  width: number;
  height: number;
  encoding: string;
  pixels: string;
};
export function framePixels(
  frame: PixelFrame,
  width: number,
  height: number,
): Uint8ClampedArray {
  if (
    frame.width !== width ||
    frame.height !== height ||
    typeof frame.pixels !== "string"
  )
    throw Error("预览像素尺寸不匹配");
  const size = Math.ceil((width * height) / 8);
  let bits: Uint8Array;
  if (frame.encoding === "mono1-msb-black-hex") {
    if (frame.pixels.length !== size * 2 || !/^[0-9a-f]+$/i.test(frame.pixels))
      throw Error("预览像素格式无效");
    bits = Uint8Array.from(frame.pixels.match(/../g)!, (value) =>
      parseInt(value, 16),
    );
  } else if (frame.encoding === "mono1-msb-black") {
    bits = Uint8Array.from(atob(frame.pixels), (value) => value.charCodeAt(0));
    if (bits.length !== size) throw Error("预览像素格式无效");
  } else throw Error("预览像素编码不受支持");
  const pixels = new Uint8ClampedArray(width * height * 4);
  for (let i = 0; i < width * height; i++) {
    const value = bits[i >> 3] & (128 >> (i % 8)) ? 0 : 255;
    pixels.set([value, value, value, 255], i * 4);
  }
  return pixels;
}
export class EditorPreview {
  private generation = 0;
  private timer: ReturnType<typeof setTimeout> | undefined;
  private lastEditFrame = 0;
  private native: boolean;
  private render: (layout: any, data: any) => Promise<PixelFrame>;
  private clear: () => void;
  private status: (message: string) => void;
  private paint: (
    pixels: Uint8ClampedArray,
    width: number,
    height: number,
  ) => void;
  private delay: number;
  constructor(
    native: boolean,
    render: (layout: any, data: any) => Promise<PixelFrame>,
    clear: () => void,
    status: (message: string) => void,
    paint: (pixels: Uint8ClampedArray, width: number, height: number) => void,
    delay = 150,
  ) {
    this.native = native;
    this.render = render;
    this.clear = clear;
    this.status = status;
    this.paint = paint;
    this.delay = delay;
  }
  invalidate() {
    this.generation++;
    clearTimeout(this.timer);
    this.lastEditFrame = 0;
    this.clear();
  }
  schedule(layout: { width: number; height: number }, data: unknown, retainFrame = false) {
    // A drag can generate dozens of frames. Retain the last good pixels only
    // for edits within this card. Account and direction switches still clear.
    if (retainFrame) {
      this.generation++;
      clearTimeout(this.timer);
    } else this.invalidate();
    const generation = this.generation;
    if (!this.native) {
      this.status(
        "未验证 · 浏览器模式没有共享 LVGL 渲染器，请在桌面应用查看像素预览",
      );
      return;
    }
    this.status("正在生成共享 LVGL 像素预览…");
    const snapshot = structuredClone({ layout, data });
    const delay = retainFrame
      ? Math.min(this.delay, Math.max(0, this.lastEditFrame + 32 - Date.now()))
      : this.delay;
    this.timer = setTimeout(async () => {
      if (retainFrame) this.lastEditFrame = Date.now();
      try {
        const frame = await this.render(snapshot.layout, snapshot.data);
        if (generation !== this.generation) return;
        this.paint(
          framePixels(frame, snapshot.layout.width, snapshot.layout.height),
          snapshot.layout.width,
          snapshot.layout.height,
        );
        this.status("共享 LVGL 像素预览 · 未经本次设备帧验证");
      } catch {
        if (generation !== this.generation) return;
        this.clear();
        this.status(
          "未验证 · 共享 LVGL 预览生成失败，请检查布局或重新打开桌面应用",
        );
      }
    }, delay);
  }
}
