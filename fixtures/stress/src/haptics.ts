import * as Haptics from 'expo-haptics';

// Fire and forget: a device without a Taptic Engine (or a simulator) rejects, and that is fine.
const run = (p: Promise<void>) => void p.catch(() => {});

/** One vocabulary for the whole app: select for choices, light/medium for taps, success/warning for outcomes. */
export const haptic = {
  select: () => run(Haptics.selectionAsync()),
  light: () => run(Haptics.impactAsync(Haptics.ImpactFeedbackStyle.Light)),
  medium: () => run(Haptics.impactAsync(Haptics.ImpactFeedbackStyle.Medium)),
  success: () => run(Haptics.notificationAsync(Haptics.NotificationFeedbackType.Success)),
  warning: () => run(Haptics.notificationAsync(Haptics.NotificationFeedbackType.Warning)),
};
