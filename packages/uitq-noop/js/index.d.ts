/** A recording's tag, or the numeric handle `trace.start` / `trace.handle` returned (faster). */
export type TraceTarget = string | number;

export type TraceValue = number | string | boolean | null | undefined | { [key: string]: TraceValue } | TraceValue[];

export type WatchProp = 'frame' | 'opacity' | 'transform' | 'backgroundColor' | 'radius' | 'shadow' | 'all';

export interface TraceOptions {
  /** Stop automatically after this many ms (default 10000, at most 300000). */
  max?: number;
  /** Buffer slots, preallocated at start (default 16384 = 5 MB, at most 262144). One slot holds up to 12 values. */
  capacity?: number;
  /** 'first' (default) stops writing when full; 'last' keeps overwriting the oldest entries. */
  keep?: 'first' | 'last';
  /** Capture Reanimated interpolate / interpolateColor calls (needs the Babel plugin). Default true. */
  interpolations?: boolean;
  /** Sample these views' rendered values natively on every frame. */
  watch?: { ids: string[]; props?: WatchProp[] };
}

export interface Trace {
  readonly installed: boolean;
  start(tag: string, options?: TraceOptions): number;
  stop(tag?: string): void;
  mark(target: TraceTarget, name: string, payload?: TraceValue): void;
  log(target: TraceTarget, name: string, value: TraceValue): void;
  style<S>(target: TraceTarget, id: string, style: S): S;
  watch(target: TraceTarget, testIDs: string | string[], props?: WatchProp[]): void;
  handle(tag: string): number;
  active(): boolean;
  /** Records an Animated.Value(XY) driven from JS; returns a function that stops listening. */
  animated(target: TraceTarget, name: string, value: { addListener(cb: (v: unknown) => void): string; removeListener(id: string): void }): () => void;
}

export const trace: Trace;
