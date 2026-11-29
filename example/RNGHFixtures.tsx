import { useState } from 'react';
import { Pressable, StyleSheet, Switch, Text, View } from 'react-native';
import { GestureDetector, RectButton, usePanGesture, useTapGesture } from 'react-native-gesture-handler';

// Gesture Handler and native controls, each with a counter of what a real tap triggered, so the e2e
// test can compare uitq's predicted receiver with what the platform did.
type Counts = { tap: number; pan: number; card: number; rb: number; inner: number; outerTap: number; pinpan: number; pinpanPan: number; swCard: number };
const zero: Counts = { tap: 0, pan: 0, card: 0, rb: 0, inner: 0, outerTap: 0, pinpan: 0, pinpanPan: 0, swCard: 0 };

export function RNGHFixtures() {
  const [c, setC] = useState(zero);
  const [sw, setSw] = useState(false);
  const bump = (k: keyof Counts) => () => setC((s) => ({ ...s, [k]: s[k] + 1 }));
  const tap = useTapGesture({ onActivate: bump('tap'), runOnJS: true });
  const pan = usePanGesture({ onActivate: bump('pan'), runOnJS: true });
  const outer = useTapGesture({ onActivate: bump('outerTap'), runOnJS: true });
  const pan2 = usePanGesture({ onActivate: bump('pinpanPan'), runOnJS: true });
  return (
    <View style={styles.wrap}>
      <GestureDetector gesture={tap}>
        <View testID="g-tap" style={styles.box}><Text>Tap</Text></View>
      </GestureDetector>
      <GestureDetector gesture={pan}>
        <View testID="g-pan" style={styles.box}><Text>Pan</Text></View>
      </GestureDetector>
      <Pressable testID="rb-card" onPress={bump('card')} style={styles.card}>
        <Text>Card</Text>
        <RectButton testID="rb" onPress={bump('rb')} style={styles.button}><Text style={styles.buttonText}>RectButton</Text></RectButton>
      </Pressable>
      <GestureDetector gesture={outer}>
        <View testID="tap-outer" style={styles.card}>
          <Pressable testID="inner" onPress={bump('inner')} style={styles.button}><Text style={styles.buttonText}>Inner</Text></Pressable>
        </View>
      </GestureDetector>
      <GestureDetector gesture={pan2}>
        <View testID="pan-outer" style={styles.card}>
          <Pressable testID="pinpan" onPress={bump('pinpan')} style={styles.button}><Text style={styles.buttonText}>In pan</Text></Pressable>
        </View>
      </GestureDetector>
      <Pressable testID="sw-card" onPress={bump('swCard')} style={styles.card}>
        <Switch testID="sw" value={sw} onValueChange={setSw} />
      </Pressable>
      <Text testID="rngh-counts" style={styles.log}>{JSON.stringify({ ...c, sw })}</Text>
    </View>
  );
}

const styles = StyleSheet.create({
  wrap: { padding: 20, gap: 10 },
  box: { height: 60, borderRadius: 12, backgroundColor: '#E8ECFF', alignItems: 'center', justifyContent: 'center' },
  card: { padding: 16, borderRadius: 16, backgroundColor: '#FFFFFF', gap: 10 },
  button: { alignSelf: 'flex-start', paddingHorizontal: 16, paddingVertical: 10, borderRadius: 10, backgroundColor: '#3B5BFD' },
  buttonText: { color: '#FFFFFF', fontWeight: '600' },
  log: { fontSize: 9, color: '#555' },
});
