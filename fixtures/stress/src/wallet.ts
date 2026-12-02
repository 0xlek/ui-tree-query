import { useSyncExternalStore } from 'react';

export type TopUp = { id: string; cents: number; source: string; time: string };
type Wallet = { balanceCents: number; topUps: TopUp[] };

let wallet: Wallet = { balanceCents: 2456280, topUps: [] };

const subscribers = new Set<() => void>();
const subscribe = (f: () => void) => {
  subscribers.add(f);
  return () => {
    subscribers.delete(f);
  };
};

/** In-memory balance and top-ups, shared by Home and the Add money sheet. */
export function useWallet() {
  return useSyncExternalStore(subscribe, () => wallet);
}

export function addMoney(cents: number, source: string) {
  const time = new Date().toLocaleTimeString('en-US', { hour: 'numeric', minute: '2-digit' });
  wallet = {
    balanceCents: wallet.balanceCents + cents,
    topUps: [{ id: `recent-topup-${wallet.topUps.length}`, cents, source, time }, ...wallet.topUps],
  };
  subscribers.forEach((f) => f());
}

export const money = (cents: number) =>
  `$${(cents / 100).toLocaleString('en-US', { minimumFractionDigits: 2, maximumFractionDigits: 2 })}`;
