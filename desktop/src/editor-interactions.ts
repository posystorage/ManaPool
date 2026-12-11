import type { Layout, Widget } from "./card-layout.ts";

const clamp = (value: number, max: number) => Math.max(0, Math.min(value, max));

export function moveWidget(layout: Layout, w: Widget, x: number, y: number) {
  const left = clamp(x, layout.width - w.width);
  const top = clamp(y, layout.height - w.height);
  if (left === w.x && top === w.y) return false;
  w.x = left;
  w.y = top;
  return true;
}

export function positionWidget(element: HTMLElement, w: Widget, zoom: number) {
  Object.assign(element.style, {
    left: w.x * zoom + "px",
    top: w.y * zoom + "px",
    width: w.width * zoom + "px",
    height: w.height * zoom + "px",
  });
}

// One capture is one edit, irrespective of the number of pointer events.
// Cancelled gestures restore the coordinates before the next render.
export function dragWidget(
  event: PointerEvent,
  element: HTMLElement,
  layout: Layout,
  w: Widget,
  zoom: number,
  preview: () => void,
  finish: (changed: boolean) => void,
) {
  const { pointerId, clientX, clientY } = event;
  const resize = (event.target as HTMLElement).classList.contains("resize-handle");
  const { x, y, width, height } = w;
  element.setPointerCapture(pointerId);
  const move = (ev: PointerEvent) => {
    if (ev.pointerId !== pointerId) return;
    const dx = Math.round((ev.clientX - clientX) / zoom);
    const dy = Math.round((ev.clientY - clientY) / zoom);
    if (resize) {
      const nextWidth = Math.max(1, clamp(width + dx, layout.width - x));
      const nextHeight = Math.max(1, clamp(height + dy, layout.height - y));
      if (w.width === nextWidth && w.height === nextHeight) return;
      w.width = nextWidth;
      w.height = nextHeight;
    } else if (!moveWidget(layout, w, x + dx, y + dy)) return;
    positionWidget(element, w, zoom);
    preview();
  };
  const stop = (ev?: PointerEvent) => {
    if (ev && ev.pointerId !== pointerId) return;
    element.removeEventListener("pointermove", move);
    element.removeEventListener("pointerup", stop);
    element.removeEventListener("pointercancel", stop);
    element.removeEventListener("lostpointercapture", stop);
    if (element.hasPointerCapture(pointerId)) element.releasePointerCapture(pointerId);
    if (ev?.type !== "pointerup") {
      Object.assign(w, { x, y, width, height });
      positionWidget(element, w, zoom);
    }
    finish(w.x !== x || w.y !== y || w.width !== width || w.height !== height);
  };
  element.addEventListener("pointermove", move);
  element.addEventListener("pointerup", stop);
  element.addEventListener("pointercancel", stop);
  element.addEventListener("lostpointercapture", stop);
  return () => stop();
}

type Actions = {
  active: () => boolean;
  dragging: () => boolean;
  cancel: () => void;
  undo: () => void;
  redo: () => void;
  save: () => void;
  nudge: (dx: number, dy: number, merge: boolean) => boolean;
};

export function bindEditorKeys(design: HTMLElement, actions: Actions) {
  const directions: Record<string, [number, number]> = {
    ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1],
  };
  let held = "";
  window.addEventListener("blur", () => { held = ""; actions.cancel(); });
  document.addEventListener("keyup", (e) => { if (held === e.key) held = ""; });
  document.addEventListener("keydown", (e) => {
    if (!actions.active() || e.defaultPrevented || e.isComposing || e.altKey ||
        document.querySelector("dialog[open]") || !(e.target instanceof HTMLElement)) return;
    if (actions.dragging()) {
      if (e.key === "Escape") { e.preventDefault(); actions.cancel(); }
      return;
    }
    const target = e.target;
    const key = e.key.toLowerCase();
    const modifier = e.ctrlKey || e.metaKey;
    const editing = target.closest("textarea,select,input,[contenteditable]");
    if (modifier && key === "s" && !e.shiftKey && (design.contains(target) || !editing)) {
      e.preventDefault();
      if (target.closest("#properties")) target.blur();
      if (!e.repeat) actions.save();
      return;
    }
    if (editing) return;
    if (modifier) {
      if (key === "z" || (key === "y" && !e.shiftKey)) {
        e.preventDefault();
        held = "";
        if (key === "z" && !e.shiftKey) actions.undo();
        else actions.redo();
      }
      return;
    }
    if (!Object.hasOwn(directions, e.key)) return;
    const [x, y] = directions[e.key];
    const step = e.shiftKey ? 10 : 1;
    if (actions.nudge(x * step, y * step, e.repeat && held === e.key)) {
      held = e.key;
      e.preventDefault();
    }
  });
}
