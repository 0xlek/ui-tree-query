import { ScrollView, Text, View } from 'react-native';
import { Gesture, GestureDetector } from 'react-native-gesture-handler';
import Animated, { runOnJS, useAnimatedStyle, useSharedValue, withTiming } from 'react-native-reanimated';
import { hit } from './hits';

const box = { width: 140, height: 100, justifyContent: 'center' as const, alignItems: 'center' as const };

export function Gestures() {
  // pinch alone: scale follows the fingers and stays
  const s = useSharedValue(1);
  const pinch = Gesture.Pinch()
    .onChange((e) => {
      s.value *= e.scaleChange;
    })
    .onEnd(() => runOnJS(hit)(`pinchEnd${Math.round(s.value * 10)}`));
  const pinchStyle = useAnimatedStyle(() => ({ transform: [{ scale: s.value }] }));

  // pinch and pan at the same time on one box
  const s2 = useSharedValue(1);
  const tx = useSharedValue(0);
  const both = Gesture.Simultaneous(
    Gesture.Pinch()
      .onChange((e) => {
        s2.value *= e.scaleChange;
      })
      .onEnd(() => runOnJS(hit)('bothPinch')),
    Gesture.Pan()
      .onChange((e) => {
        tx.value += e.changeX;
      })
      .onEnd(() => runOnJS(hit)('bothPan')),
  );
  const bothStyle = useAnimatedStyle(() => ({ transform: [{ translateX: tx.value }, { scale: s2.value }] }));

  // a horizontal-only pan inside a vertical ScrollView: vertical drags must scroll instead
  const hx = useSharedValue(0);
  const hpan = Gesture.Pan()
    .activeOffsetX([-10, 10])
    .failOffsetY([-10, 10])
    .onChange((e) => {
      hx.value += e.changeX;
    })
    .onEnd(() => {
      runOnJS(hit)('hpan');
      hx.value = withTiming(0);
    });
  const hStyle = useAnimatedStyle(() => ({ transform: [{ translateX: hx.value }] }));

  // single tap waits for the double tap to fail
  const dbl = Gesture.Tap()
    .numberOfTaps(2)
    .onEnd(() => runOnJS(hit)('double'));
  const single = Gesture.Tap()
    .requireExternalGestureToFail(dbl)
    .onEnd(() => runOnJS(hit)('single'));
  const taps = Gesture.Exclusive(dbl, single);

  const long = Gesture.LongPress()
    .minDuration(500)
    .onStart(() => runOnJS(hit)('long'));

  return (
    <ScrollView testID="gs-scroll" contentContainerStyle={{ padding: 12, gap: 14 }}>
      <GestureDetector gesture={pinch}>
        <Animated.View testID="gs-pinch" style={[box, { backgroundColor: '#9cf' }, pinchStyle]}>
          <Text>pinch</Text>
        </Animated.View>
      </GestureDetector>
      <GestureDetector gesture={both}>
        <Animated.View testID="gs-both" style={[box, { backgroundColor: '#fc9' }, bothStyle]}>
          <Text>pinch+pan</Text>
        </Animated.View>
      </GestureDetector>
      <GestureDetector gesture={hpan}>
        <Animated.View testID="gs-hpan" style={[box, { width: 300, backgroundColor: '#c9f' }, hStyle]}>
          <Text>horizontal pan only</Text>
        </Animated.View>
      </GestureDetector>
      <GestureDetector gesture={taps}>
        <View testID="gs-taps" style={[box, { backgroundColor: '#9f9' }]}>
          <Text>single / double</Text>
        </View>
      </GestureDetector>
      <GestureDetector gesture={long}>
        <View testID="gs-long" style={[box, { backgroundColor: '#f99' }]}>
          <Text>long press</Text>
        </View>
      </GestureDetector>
      <View style={{ height: 600 }} />
    </ScrollView>
  );
}
