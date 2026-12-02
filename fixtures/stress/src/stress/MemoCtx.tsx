import { createContext, memo, useCallback, useContext, useEffect, useMemo, useState } from 'react';
import { Pressable, Text, View } from 'react-native';
import { countRender, hit } from './hits';

// The provider's value is a new object on every tick, but ThemeUser reads only `theme`, which never
// changes: its renders are wasted (context fan-out). InlineCard is memoized but gets a new style
// object and a new callback each time (unstable props). StableCard gets stable ones and never renders
// again. Every tick renders MemoCtx once.
const Ctx = createContext({ tick: 0, theme: 'light' });

const ThemeUser = memo(function ThemeUser({ i }: { i: number }) {
  const { theme } = useContext(Ctx);
  countRender('ThemeUser');
  return <Text testID={`mc-theme-${i}`} style={{ fontSize: 10 }}>{theme}</Text>;
});

function TickUser() {
  const { tick } = useContext(Ctx);
  countRender('TickUser');
  return <Text testID="mc-tick">tick {tick}</Text>;
}

const InlineCard = memo(function InlineCard({ style, onPress }: { style: object; onPress: () => void }) {
  countRender('InlineCard');
  return (
    <Pressable testID="mc-inline" onPress={onPress} style={style}>
      <Text>inline</Text>
    </Pressable>
  );
});

const StableCard = memo(function StableCard({ style, onPress }: { style: object; onPress: () => void }) {
  countRender('StableCard');
  return (
    <Pressable testID="mc-stable" onPress={onPress} style={style}>
      <Text>stable</Text>
    </Pressable>
  );
});

export function MemoCtx() {
  const [tick, setTick] = useState(0);
  const [run, setRun] = useState(false);
  countRender('MemoCtx');
  // 10 ticks, 50 ms apart, then stops by itself
  useEffect(() => {
    if (!run) return;
    let n = 0;
    const id = setInterval(() => {
      setTick((t) => t + 1);
      if (++n === 10) {
        clearInterval(id);
        setRun(false);
      }
    }, 50);
    return () => clearInterval(id);
  }, [run]);
  const stableStyle = useMemo(() => ({ padding: 6, backgroundColor: '#cfc' }), []);
  const stablePress = useCallback(() => hit('stable'), []);
  return (
    <View style={{ padding: 10, gap: 8 }}>
      <Pressable
        testID="mc-run"
        onPress={() => {
          hit('run');
          setRun(true);
        }}
        style={{ padding: 8, backgroundColor: '#eee', alignSelf: 'flex-start' }}
      >
        <Text>10 ticks</Text>
      </Pressable>
      <Ctx.Provider value={{ tick, theme: 'light' }}>
        <TickUser />
        <View style={{ flexDirection: 'row', gap: 4 }}>
          {[0, 1, 2, 3, 4].map((i) => (
            <ThemeUser key={i} i={i} />
          ))}
        </View>
      </Ctx.Provider>
      <InlineCard style={{ padding: 6, backgroundColor: '#fcc' }} onPress={() => hit('inline')} />
      <StableCard style={stableStyle} onPress={stablePress} />
    </View>
  );
}
