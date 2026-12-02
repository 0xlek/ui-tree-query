import { useState } from 'react';
import { Pressable, StyleSheet, Text, View } from 'react-native';
import { ModalBottomSheet } from '@swmansion/react-native-bottom-sheet';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import { haptic } from './haptics';
import { c, r, s, t, tabular } from './theme';
import { addMoney, money } from './wallet';

const amounts = [5000, 10000, 25000, 50000];
const sources = [
  { id: 'add-money-source-card', label: 'Visa •• 0921', caption: 'Debit card · instant' },
  { id: 'add-money-source-bank', label: 'Chase •• 7730', caption: 'Bank transfer · 1–3 days' },
];

/** Top up Checking: pick an amount and a source, then add it. Sized to its content. */
export function AddMoneySheet({ open, onClose }: { open: boolean; onClose: () => void }) {
  const insets = useSafeAreaInsets();
  const [cents, setCents] = useState(10000);
  const [source, setSource] = useState(sources[0].id);
  const from = sources.find((x) => x.id === source)!;

  return (
    <ModalBottomSheet
      index={open ? 1 : 0}
      detents={[0, 'content']}
      onIndexChange={(i) => {
        if (i === 0) onClose();
      }}
      scrimColor="rgba(17,17,19,0.35)"
      scrimAccessibilityLabel="Close Add money"
      surface={<View style={[StyleSheet.absoluteFill, { backgroundColor: c.surface }]} />}
      surfaceStyle={{ borderTopLeftRadius: r.lg, borderTopRightRadius: r.lg }}
    >
      <View testID="add-money-sheet" style={[styles.body, { paddingBottom: insets.bottom + s[4] }]}>
        <View style={styles.grabber} />
        <Text style={styles.title} accessibilityRole="header">
          Add money
        </Text>
        <Text style={styles.caption}>To Checking •• 4821</Text>

        <Text style={styles.amount} testID="add-money-amount">
          {money(cents)}
        </Text>
        <View style={styles.chips} testID="add-money-amounts">
          {amounts.map((a) => (
            <Pressable
              key={a}
              testID={`add-money-amount-${a / 100}`}
              accessibilityRole="button"
              accessibilityState={{ selected: a === cents }}
              onPress={() => {
                haptic.select();
                setCents(a);
              }}
              style={[styles.chip, a === cents && styles.chipOn]}
            >
              <Text style={[styles.chipText, a === cents && styles.chipTextOn]}>${a / 100}</Text>
            </Pressable>
          ))}
        </View>

        <Text style={styles.section}>From</Text>
        {sources.map((x) => (
          <Pressable
            key={x.id}
            testID={x.id}
            accessibilityRole="radio"
            accessibilityState={{ checked: x.id === source }}
            accessibilityLabel={`${x.label}, ${x.caption}`}
            onPress={() => {
              haptic.select();
              setSource(x.id);
            }}
            style={styles.source}
          >
            <View style={styles.sourceMain}>
              <Text style={styles.sourceLabel}>{x.label}</Text>
              <Text style={styles.caption}>{x.caption}</Text>
            </View>
            <View style={[styles.radio, x.id === source && styles.radioOn]} />
          </Pressable>
        ))}

        <Pressable
          testID="add-money-confirm"
          accessibilityRole="button"
          onPress={() => {
            haptic.success();
            addMoney(cents, from.label);
            onClose();
          }}
          style={({ pressed }) => [styles.cta, pressed && { opacity: 0.8 }]}
        >
          <Text style={styles.ctaText}>Add {money(cents)}</Text>
        </Pressable>
      </View>
    </ModalBottomSheet>
  );
}

const styles = StyleSheet.create({
  body: { paddingHorizontal: s[5], paddingTop: s[2] },
  grabber: { alignSelf: 'center', width: 36, height: 5, borderRadius: 3, backgroundColor: c.line, marginBottom: s[4] },
  title: { ...t.headline, color: c.ink },
  caption: { ...t.caption, color: c.ink2 },
  amount: { ...t.display, ...tabular, color: c.ink, marginTop: s[5], textAlign: 'center' },
  chips: { flexDirection: 'row', gap: s[2], marginTop: s[4] },
  chip: { flex: 1, height: 40, borderRadius: r.pill, backgroundColor: c.fill, alignItems: 'center', justifyContent: 'center' },
  chipOn: { backgroundColor: c.brand },
  chipText: { ...t.bodyStrong, ...tabular, color: c.ink },
  chipTextOn: { color: c.brandInk },
  section: { ...t.caption, fontWeight: '600', color: c.ink2, marginTop: s[6], marginBottom: s[1] },
  source: { flexDirection: 'row', alignItems: 'center', paddingVertical: s[3], gap: s[3] },
  sourceMain: { flex: 1 },
  sourceLabel: { ...t.bodyStrong, color: c.ink },
  radio: { width: 22, height: 22, borderRadius: 11, borderWidth: 2, borderColor: c.line },
  radioOn: { borderColor: c.brand, borderWidth: 7 },
  cta: { marginTop: s[5], height: 52, borderRadius: r.pill, backgroundColor: c.brand, alignItems: 'center', justifyContent: 'center' },
  ctaText: { ...t.bodyStrong, color: c.brandInk },
});
