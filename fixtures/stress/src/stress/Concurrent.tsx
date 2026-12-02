import { createContext, memo, useContext, useDeferredValue, useState, useTransition } from 'react';
import { Pressable, Text, TextInput, View } from 'react-native';
import { useRouter } from 'expo-router';
import { countRender, hit } from './hits';

// 12 consumers read only `theme` from a context whose value object changes on every bump:
// each bump renders 13 consumers and only Ticker changes anything (context fan-out).
const Ctx = createContext({ n: 0, theme: 'light' });
const Reader = memo(function Reader({ i }: { i: number }) {
  const { theme } = useContext(Ctx);
  countRender('Reader');
  return <Text testID={`cx-r-${i}`} style={{ fontSize: 9 }}>{theme}</Text>;
});
function Ticker() {
  const { n } = useContext(Ctx);
  countRender('Ticker');
  return <Text testID="cx-n">n {n}</Text>;
}

// About 1 ms of work per item, 60 items: one Heavy render costs about 60 ms of JS.
function Heavy({ q }: { q: string }) {
  countRender('Heavy');
  const t0 = Date.now();
  while (Date.now() - t0 < 60) {}
  return <Text testID="cx-heavy">heavy for {JSON.stringify(q)}</Text>;
}
const MemoHeavy = memo(Heavy);

export function Concurrent() {
  const router = useRouter();
  const [n, setN] = useState(0);
  const [tq, setTq] = useState('');
  const [pending, start] = useTransition();
  const [text, setText] = useState('');
  const deferred = useDeferredValue(text);
  countRender('Concurrent');
  return (
    <View style={{ padding: 10, gap: 8 }}>
      <View style={{ flexDirection: 'row', gap: 6, flexWrap: 'wrap' }}>
        <Pressable testID="cx-bump" onPress={() => { hit('bump'); setN((x) => x + 1); }} style={{ padding: 8, backgroundColor: '#eee' }}>
          <Text>bump context</Text>
        </Pressable>
        <Pressable
          testID="cx-trans"
          onPress={() => {
            hit('trans');
            start(() => setTq((q) => q + 't'));
          }}
          style={{ padding: 8, backgroundColor: '#eee' }}
        >
          <Text>{pending ? 'pending…' : 'transition'}</Text>
        </Pressable>
        <Pressable testID="cx-push" onPress={() => { hit('push'); router.push('/notifications'); }} style={{ padding: 8, backgroundColor: '#eee' }}>
          <Text>push</Text>
        </Pressable>
      </View>
      <Ctx.Provider value={{ n, theme: 'light' }}>
        <Ticker />
        <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 3 }}>
          {Array.from({ length: 12 }, (_, i) => (
            <Reader key={i} i={i} />
          ))}
        </View>
      </Ctx.Provider>
      <Text testID="cx-tq">transition value {JSON.stringify(tq)}</Text>
      <MemoHeavy q={tq} />
      <TextInput testID="cx-input" value={text} onChangeText={setText} placeholder="deferred" style={{ borderWidth: 1, borderColor: '#999', padding: 8 }} />
      <MemoHeavy q={deferred} />
    </View>
  );
}
