import type { Layout } from "./card-layout.ts";
import type { LayoutMode } from "./device-layouts.ts";

type Snapshot = { layout: Layout; selected: string };
type Track = { past: Snapshot[]; present: Snapshot; future: Snapshot[] };

// Store only card data. Account metadata, query results and credentials never
// participate in undo, even when a refresh arrives in the middle of an edit.
export class EditorHistory {
  private tracks = new Map<string, Track>();
  private current?: Track;

  open(account: string, mode: LayoutMode, layout: Layout) {
    const key = account + "/" + mode;
    const track = this.tracks.get(key);
    if (track && JSON.stringify(track.present.layout) === JSON.stringify(layout)) {
      this.current = track;
    } else {
      // An external replacement invalidates edits to the previous document.
      this.current = { past: [], present: { layout: structuredClone(layout), selected: "" }, future: [] };
      this.tracks.set(key, this.current);
    }
    return this.current.present.selected;
  }

  forget(account: string) {
    for (const mode of ["side", "stack"]) {
      const key = account + "/" + mode;
      if (this.current === this.tracks.get(key)) this.current = undefined;
      this.tracks.delete(key);
    }
  }

  select(id: string) {
    if (this.current) this.current.present.selected = id;
  }

  commit(layout: Layout, selected: string, merge = false) {
    const track = this.current;
    if (!track || JSON.stringify(track.present.layout) === JSON.stringify(layout)) return false;
    if (!merge || !track.past.length || track.future.length) {
      track.past.push(track.present);
      if (track.past.length > 60) track.past.shift();
    }
    track.future.length = 0;
    track.present = { layout: structuredClone(layout), selected };
    return true;
  }

  get canUndo() { return !!this.current?.past.length; }
  get canRedo() { return !!this.current?.future.length; }

  step(direction: "undo" | "redo") {
    const track = this.current;
    if (!track) return;
    const [from, to] = direction === "undo" ? [track.past, track.future] : [track.future, track.past];
    const next = from.pop();
    if (!next) return;
    to.push(track.present);
    track.present = next;
    return structuredClone(next);
  }
}
