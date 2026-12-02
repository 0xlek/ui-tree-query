import { Component, createContext, lazy, memo, Suspense, useContext, useEffect, useState } from 'react';
import { Pressable, Text, View } from 'react-native';
import { countRender, hit } from './hits';

const btn = { paddingHorizontal: 8, paddingVertical: 6, backgroundColor: '#eee' };
const Tick = createContext(0);

// 10 consumers read the ticking context; 10 memoized siblings do not.
const Consumer = memo(function Consumer({ i }: { i: number }) {
  const v = useContext(Tick);
  countRender('Consumer');
  return <Text testID={`st-c-${i}`} style={{ fontSize: 10 }}>{v}</Text>;
});
const Bystander = memo(function Bystander({ i }: { i: number }) {
  countRender('Bystander');
  return <Text testID={`st-b-${i}`} style={{ fontSize: 10 }}>b{i}</Text>;
});

function Counter({ n }: { n: number }) {
  countRender('Counter');
  return <Text testID="st-count">count {n}</Text>;
}

function Bomb({ armed }: { armed: boolean }) {
  if (armed) throw new Error('stress bomb');
  return <Text testID="st-bomb">bomb idle</Text>;
}

class Boundary extends Component<{ children: React.ReactNode }, { err: string | null }> {
  state = { err: null as string | null };
  static getDerivedStateFromError(e: Error) {
    return { err: e.message };
  }
  render() {
    if (this.state.err)
      return (
        <Pressable testID="st-boundary" onPress={() => this.setState({ err: null })} style={btn}>
          <Text>caught: {this.state.err}</Text>
        </Pressable>
      );
    return this.props.children;
  }
}

// Suspends for 800 ms the first time it renders after each "suspend" press.
let pending: Promise<void> | null = null;
let ready = false;
function Slow() {
  if (!ready) {
    pending ??= new Promise((r) => setTimeout(() => ((ready = true), (pending = null), r()), 800));
    throw pending;
  }
  return <Text testID="st-slow">slow ready</Text>;
}
const LazyText = lazy(() => new Promise<{ default: () => React.JSX.Element }>((r) => setTimeout(() => r({ default: () => <Text testID="st-lazy">lazy ready</Text> }), 600)));

export function Storm() {
  const [n, setN] = useState(0);
  const [tick, setTick] = useState(0);
  const [ticking, setTicking] = useState(false);
  const [armed, setArmed] = useState(false);
  const [slow, setSlow] = useState(false);
  const [lazyOn, setLazyOn] = useState(false);
  const [crash, setCrash] = useState(false);
  if (crash) throw new Error('stress uncaught crash');

  // context churn: a new value every 16 ms for 2 s, then stops by itself
  useEffect(() => {
    if (!ticking) return;
    const id = setInterval(() => setTick((t) => t + 1), 16);
    const stop = setTimeout(() => setTicking(false), 2000);
    return () => {
      clearInterval(id);
      clearTimeout(stop);
    };
  }, [ticking]);

  return (
    <View style={{ padding: 10, gap: 8 }}>
      <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 6 }}>
        <Pressable
          testID="st-sync"
          onPress={() => {
            hit('sync');
            for (let i = 0; i < 1000; i++) setN((x) => x + 1);
          }}
          style={btn}
        >
          <Text>1000 sync</Text>
        </Pressable>
        <Pressable
          testID="st-async"
          onPress={() => {
            hit('async');
            for (let i = 0; i < 50; i++) setTimeout(() => setN((x) => x + 1), i * 5);
          }}
          style={btn}
        >
          <Text>50 timers</Text>
        </Pressable>
        <Pressable
          testID="st-micro"
          onPress={() => {
            hit('micro');
            for (let i = 0; i < 50; i++) Promise.resolve().then(() => setN((x) => x + 1));
          }}
          style={btn}
        >
          <Text>50 microtasks</Text>
        </Pressable>
        <Pressable
          testID="st-tick"
          onPress={() => {
            hit('tick');
            setTicking(true);
          }}
          style={btn}
        >
          <Text>context 2s</Text>
        </Pressable>
        <Pressable testID="st-arm" onPress={() => setArmed((a) => !a)} style={btn}>
          <Text>throw</Text>
        </Pressable>
        <Pressable
          testID="st-suspend"
          onPress={() => {
            ready = false;
            setSlow((s) => !s);
          }}
          style={btn}
        >
          <Text>suspend</Text>
        </Pressable>
        <Pressable testID="st-lazy-on" onPress={() => setLazyOn(true)} style={btn}>
          <Text>lazy</Text>
        </Pressable>
        <Pressable testID="st-crash" onPress={() => setCrash(true)} style={[btn, { backgroundColor: '#fcc' }]}>
          <Text>crash</Text>
        </Pressable>
      </View>
      <Counter n={n} />
      <Text testID="st-tick-value">tick {tick}</Text>
      <Tick.Provider value={tick}>
        <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 4 }}>
          {Array.from({ length: 10 }, (_, i) => (
            <Consumer key={`c${i}`} i={i} />
          ))}
          {Array.from({ length: 10 }, (_, i) => (
            <Bystander key={`b${i}`} i={i} />
          ))}
        </View>
      </Tick.Provider>
      <Boundary>
        <Bomb armed={armed} />
      </Boundary>
      <Suspense fallback={<Text testID="st-fallback">loading…</Text>}>
        {slow && <Slow />}
        {lazyOn && <LazyText />}
      </Suspense>
    </View>
  );
}
