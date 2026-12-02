import { useSyncExternalStore } from 'react';

// Ground-truth counters for the stress screens: every handler bumps one, and the screen shows them.
const counts: Record<string, number> = {};
const subs = new Set<() => void>();
let version = 0;

export function hit(name: string) {
  counts[name] = (counts[name] ?? 0) + 1;
  version++;
  subs.forEach((f) => f());
}

export function resetHits() {
  for (const k of Object.keys(counts)) delete counts[k];
  version++;
  subs.forEach((f) => f());
}

export function hitsText() {
  return Object.keys(counts)
    .sort()
    .map((k) => `${k}:${counts[k]}`)
    .join(' ');
}

export function useHits() {
  useSyncExternalStore(
    (f) => {
      subs.add(f);
      return () => subs.delete(f);
    },
    () => version,
  );
  return hitsText();
}

// Render counters kept outside React, so reading them does not render anything.
export const renders: Record<string, number> = {};
export function countRender(name: string) {
  renders[name] = (renders[name] ?? 0) + 1;
}
