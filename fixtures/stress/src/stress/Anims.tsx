import { useEffect, useRef, useState } from 'react';
import { Animated as RNAnimated, LayoutAnimation, Pressable, ScrollView, Text, View } from 'react-native';
import { Gesture, GestureDetector } from 'react-native-gesture-handler';
import Animated, {
  cancelAnimation,
  Easing,
  FadeIn,
  FadeOut,
  LinearTransition,
  useAnimatedStyle,
  useSharedValue,
  withRepeat,
  withTiming,
} from 'react-native-reanimated';
import { countRender, hit } from './hits';

const btn = { paddingHorizontal: 8, paddingVertical: 6, backgroundColor: '#eee' };
const BURST = 40;

function BurstBox({ i, go }: { i: number; go: number }) {
  const w = useSharedValue(10);
  useEffect(() => {
    if (go) w.value = withTiming(w.value > 50 ? 10 : 100, { duration: 500 });
  }, [go, w]);
  const st = useAnimatedStyle(() => ({ width: w.value }));
  return <Animated.View testID={`an-b-${i}`} style={[{ height: 4, backgroundColor: '#69c', marginBottom: 1 }, st]} />;
}

export function Anims() {
  const spin = useSharedValue(0);
  const [loop, setLoop] = useState(false);
  const native = useRef(new RNAnimated.Value(0)).current;
  const js = useRef(new RNAnimated.Value(0)).current;
  const [rnLoops, setRnLoops] = useState(false);
  const [go, setGo] = useState(0);
  const [tall, setTall] = useState(false);
  const [shown, setShown] = useState(true);
  const dx = useSharedValue(0);

  useEffect(() => {
    if (loop) spin.value = withRepeat(withTiming(spin.value + 360, { duration: 1000, easing: Easing.linear }), -1);
    else cancelAnimation(spin);
  }, [loop, spin]);

  useEffect(() => {
    if (!rnLoops) {
      native.stopAnimation();
      js.stopAnimation();
      return;
    }
    const a = RNAnimated.loop(RNAnimated.timing(native, { toValue: 1, duration: 800, useNativeDriver: true }));
    const b = RNAnimated.loop(RNAnimated.timing(js, { toValue: 1, duration: 800, useNativeDriver: false }));
    // ground truth for the JS-driven loop: one call per JS frame that moved it
    const l = js.addListener(() => countRender('jsTick'));
    a.start();
    b.start();
    return () => {
      js.removeListener(l);
      a.stop();
      b.stop();
    };
  }, [rnLoops, native, js]);

  const spinStyle = useAnimatedStyle(() => ({ transform: [{ rotate: `${spin.value}deg` }] }));
  const dragStyle = useAnimatedStyle(() => ({ transform: [{ translateX: dx.value }] }));
  const pan = Gesture.Pan()
    .onChange((e) => {
      dx.value += e.changeX;
    })
    .onEnd(() => {
      dx.value = withTiming(0, { duration: 300 });
    });

  return (
    <ScrollView testID="an-scroll" contentContainerStyle={{ padding: 10, gap: 8 }}>
      <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 6 }}>
        <Pressable testID="an-loop-toggle" onPress={() => setLoop((l) => !l)} style={btn}>
          <Text>{loop ? 'stop spin' : 'spin'}</Text>
        </Pressable>
        <Pressable testID="an-rn-toggle" onPress={() => setRnLoops((l) => !l)} style={btn}>
          <Text>{rnLoops ? 'stop rn' : 'rn loops'}</Text>
        </Pressable>
        <Pressable
          testID="an-burst"
          onPress={() => {
            hit('burst');
            setGo((g) => g + 1);
          }}
          style={btn}
        >
          <Text>burst</Text>
        </Pressable>
        <Pressable
          testID="an-layout"
          onPress={() => {
            LayoutAnimation.configureNext(LayoutAnimation.create(400, 'easeInEaseOut', 'scaleXY'));
            setTall((t) => !t);
          }}
          style={btn}
        >
          <Text>layoutanim</Text>
        </Pressable>
        {/* 20 JS stalls of 100 ms, one every 250 ms: JS-driven animations miss frames, native ones don't */}
        <Pressable
          testID="an-jank"
          onPress={() => {
            hit('jank');
            for (let i = 0; i < 20; i++)
              setTimeout(() => {
                const t0 = Date.now();
                while (Date.now() - t0 < 100) {}
                countRender('stall');
              }, 100 + i * 250);
          }}
          style={btn}
        >
          <Text>jank</Text>
        </Pressable>
        <Pressable testID="an-enter" onPress={() => setShown((s) => !s)} style={btn}>
          <Text>{shown ? 'exit' : 'enter'}</Text>
        </Pressable>
      </View>
      <View style={{ flexDirection: 'row', gap: 20, alignItems: 'center', height: 70 }}>
        <Animated.View testID="an-spin" style={[{ width: 50, height: 50, backgroundColor: '#f96' }, spinStyle]} />
        <RNAnimated.View
          testID="an-native"
          style={{ width: 30, height: 30, backgroundColor: '#6c6', transform: [{ translateX: native.interpolate({ inputRange: [0, 1], outputRange: [0, 60] }) }] }}
        />
        <RNAnimated.View testID="an-js" style={{ width: 30, height: 30, backgroundColor: '#66c', opacity: js.interpolate({ inputRange: [0, 1], outputRange: [1, 0.2] }) }} />
      </View>
      <View testID="an-lbox" style={{ height: tall ? 200 : 40, backgroundColor: '#cce' }}>
        <Text>layout box</Text>
      </View>
      <View testID="an-enter-wrap" style={{ minHeight: 10 }}>
        {shown &&
          [0, 1, 2, 3, 4].map((i) => (
            <Animated.View
              key={i}
              testID={`an-item-${i}`}
              entering={FadeIn.duration(300).delay(i * 80)}
              exiting={FadeOut.duration(300)}
              layout={LinearTransition}
              style={{ height: 24, backgroundColor: '#ecc', marginBottom: 2 }}
            />
          ))}
      </View>
      <GestureDetector gesture={pan}>
        <Animated.View testID="an-drag" style={[{ width: 80, height: 60, backgroundColor: '#fd6', justifyContent: 'center', alignItems: 'center' }, dragStyle]}>
          <Text>drag</Text>
        </Animated.View>
      </GestureDetector>
      <View testID="an-burst-wrap">
        {Array.from({ length: BURST }, (_, i) => (
          <BurstBox key={i} i={i} go={go} />
        ))}
      </View>
    </ScrollView>
  );
}
