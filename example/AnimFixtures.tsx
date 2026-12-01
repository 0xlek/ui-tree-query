import { useRef, useState } from 'react';
import { Animated as RNAnimated, Pressable, StyleSheet, Text, View } from 'react-native';
import Animated, {
  Extrapolation,
  interpolate,
  interpolateColor,
  useAnimatedStyle,
  useSharedValue,
  withSpring,
  withTiming,
} from 'react-native-reanimated';
import { runOnUIAsync } from 'react-native-worklets';
import { trace } from '@0xlek/ui-tree-query';

// Animation fixtures for the trace recorder:
// - anim-box: Reanimated spring (overshoots) + timing, interpolate / interpolateColor, recorded with
//   trace.style from the worklet; the rotation deliberately extrapolates past its range on overshoot.
// - anim-native: RN Animated on the native driver, visible only to the native view sampler.
// - trace-bench: measures the cost of trace calls on the JS and UI threads (ns per call).
export function AnimFixtures() {
  const progress = useSharedValue(0);
  const x = useSharedValue(0);
  const native = useRef(new RNAnimated.Value(0)).current;
  const [bench, setBench] = useState('');
  // anim-tail-box: an underdamped spring with a tiny rest threshold, inside its own component: it
  // keeps moving by fractions of a point for seconds (perf's animation-tail, and a deep view's name).
  const tail = useSharedValue(0);
  const [tailRuns, setTailRuns] = useState(0);
  const tailStyle = useAnimatedStyle(() => ({ transform: [{ translateX: tail.value }] }));
  const runTail = () => {
    tail.value = withSpring(tail.value > 30 ? 0 : 60, { stiffness: 180, damping: 10, energyThreshold: 1e-12 });
    setTailRuns((n) => n + 1);
  };

  const boxStyle = useAnimatedStyle(() =>
    trace.style('anim', 'anim-box', {
      opacity: interpolate(progress.value, [0, 1], [0.4, 1], Extrapolation.CLAMP),
      backgroundColor: interpolateColor(progress.value, [0, 1], ['#3B5BFD', '#12A150']),
      transform: [{ translateX: x.value }, { rotate: `${interpolate(x.value, [0, 120], [0, 15])}deg` }],
    })
  );

  const run = () => {
    const to = x.value > 60 ? 0 : 120;
    trace.mark('anim', 'run', { to });
    x.value = withSpring(to, { duration: 600, dampingRatio: 0.5 });
    progress.value = withTiming(to ? 1 : 0, { duration: 400 });
    RNAnimated.timing(native, { toValue: to ? 1 : 0, duration: 300, useNativeDriver: true }).start();
  };

  const runBench = async () => {
    const n = 50000;
    const r: Record<string, number> = {};
    const per = (t0: number) => Math.round(((performance.now() - t0) * 1e6) / n);
    const empty = (_a: unknown, _b: unknown, _c: unknown) => {};
    trace.stop('bench');
    let t0 = performance.now();
    for (let i = 0; i < n; i++) empty('bench', 'v', i);
    r.jsEmptyFunction = per(t0);
    t0 = performance.now();
    for (let i = 0; i < n; i++) trace.log('bench', 'v', i);
    r.jsNotRecording = per(t0);
    const h = trace.start('bench', { capacity: 65536, keep: 'last', max: 60000, interpolations: false });
    t0 = performance.now();
    for (let i = 0; i < n; i++) trace.log('bench', 'v', i);
    r.jsNumberByTag = per(t0);
    t0 = performance.now();
    for (let i = 0; i < n; i++) trace.log(h, 'v', i);
    r.jsNumberByHandle = per(t0);
    t0 = performance.now();
    for (let i = 0; i < n; i++) trace.log(h, 'p', { x: i, y: i, s: 1 });
    r.jsObject3 = per(t0);
    const ui = await runOnUIAsync(
      (count: number, handle: number) => {
        'worklet';
        const out: Record<string, number> = {};
        const ns = (s: number) => Math.round(((performance.now() - s) * 1e6) / count);
        const empty = (_a: unknown, _b: unknown, _c: unknown) => {
          'worklet';
        };
        let s = performance.now();
        for (let i = 0; i < count; i++) empty(handle, 'v', i);
        out.uiEmptyFunction = ns(s);
        s = performance.now();
        for (let i = 0; i < count; i++) trace.log(handle, 'v', i);
        out.uiNumberByHandle = ns(s);
        s = performance.now();
        for (let i = 0; i < count; i++) trace.log('bench', 'v', i);
        out.uiNumberByTag = ns(s);
        s = performance.now();
        for (let i = 0; i < count; i++) trace.style(handle, 'b', { opacity: 0.5, transform: [{ translateX: i }] });
        out.uiStyle2 = ns(s);
        return out;
      },
      n,
      h
    );
    trace.stop('bench');
    setBench(JSON.stringify({ ...r, ...ui }));
  };

  return (
    <View style={styles.wrap}>
      <View style={styles.row}>
        <Pressable testID="anim-run" onPress={run} style={styles.button}>
          <Text>Animate</Text>
        </Pressable>
        <Pressable testID="trace-bench" onPress={runBench} style={styles.button}>
          <Text>Bench</Text>
        </Pressable>
        <Pressable testID="anim-tail-run" onPress={runTail} style={styles.button}>
          <Text>Tail</Text>
        </Pressable>
        <Pressable testID="js-error" onPress={() => console.error('uitq fixture: an error during a gesture')} style={styles.button}>
          <Text>Error</Text>
        </Pressable>
        <Pressable testID="js-throw" onPress={() => { throw new Error('thrown here'); }} style={styles.button}>
          <Text>Throw</Text>
        </Pressable>
      </View>
      <TailBox runs={tailRuns} style={tailStyle} />
      <Animated.View testID="anim-box" style={[styles.box, boxStyle]} />
      <RNAnimated.View
        testID="anim-native"
        style={[
          styles.box,
          {
            opacity: native.interpolate({ inputRange: [0, 1], outputRange: [1, 0.3] }),
            transform: [{ translateX: native.interpolate({ inputRange: [0, 1], outputRange: [0, 120] }) }],
          },
        ]}
      />
      <Text testID="bench-result" style={styles.bench}>{bench}</Text>
    </View>
  );
}

function TailBox({ runs, style }: { runs: number; style: object }) {
  return (
    <View testID="anim-tail-wrap" accessibilityLabel={`runs ${runs}`} style={styles.tailWrap}>
      <Animated.View testID="anim-tail-box" style={[styles.tailBox, style]} />
    </View>
  );
}

const styles = StyleSheet.create({
  tailWrap: { height: 24 },
  tailBox: { width: 24, height: 24, borderRadius: 6, backgroundColor: '#9B51E0' },
  wrap: { padding: 20, gap: 12 },
  row: { flexDirection: 'row', gap: 12 },
  button: { paddingHorizontal: 14, paddingVertical: 8, borderRadius: 8, backgroundColor: '#E8ECFF' },
  box: { width: 60, height: 60, borderRadius: 12, backgroundColor: '#F2994A' },
  bench: { fontSize: 11 },
});
