import { useEffect, useState } from 'react';
import { FlatList, Pressable, Text, View } from 'react-native';
import { hit } from './hits';

const ROW = 44;
const N = 3000;
const base = Array.from({ length: N }, (_, i) => i);
let next = -1;

function Deep({ n }: { n: number }): React.JSX.Element {
  if (n === 0)
    return (
      <Pressable testID="ls-deep-leaf" onPress={() => hit('deepLeaf')} style={{ width: 80, height: 24, backgroundColor: '#9c9' }}>
        <Text>leaf</Text>
      </Pressable>
    );
  return (
    <View testID={n % 50 === 0 ? `ls-deep-${n}` : undefined} style={{ paddingLeft: n % 2 }}>
      <Deep n={n - 1} />
    </View>
  );
}

export function Lists() {
  const [items, setItems] = useState(base);
  const [churn, setChurn] = useState(false);
  const [gen, setGen] = useState(0);
  const [deep, setDeep] = useState(false);

  // While churning, every 50 ms the list gains a row at the top and loses one at the bottom,
  // so every visible row moves down one slot and keeps its id.
  useEffect(() => {
    if (!churn) return;
    const id = setInterval(() => setItems((a) => [next--, ...a.slice(0, -1)]), 50);
    return () => clearInterval(id);
  }, [churn]);

  return (
    <View style={{ flex: 1 }}>
      <View style={{ flexDirection: 'row', gap: 6, padding: 6, flexWrap: 'wrap' }}>
        <Pressable testID="ls-churn" onPress={() => setChurn((c) => !c)} style={{ padding: 6, backgroundColor: churn ? '#fc9' : '#eee' }}>
          <Text>{churn ? 'stop churn' : 'churn'}</Text>
        </Pressable>
        <Pressable testID="ls-remount" onPress={() => setGen((g) => g + 1)} style={{ padding: 6, backgroundColor: '#eee' }}>
          <Text>remount</Text>
        </Pressable>
        <Pressable testID="ls-deep-toggle" onPress={() => setDeep((d) => !d)} style={{ padding: 6, backgroundColor: '#eee' }}>
          <Text>{deep ? 'list' : 'deep'}</Text>
        </Pressable>
        <Text testID="ls-first">first {items[0]}</Text>
      </View>
      {deep ? (
        <Deep n={400} />
      ) : (
        <FlatList
          key={gen}
          testID="ls-list"
          data={items}
          keyExtractor={(i) => String(i)}
          getItemLayout={(_, index) => ({ length: ROW, offset: ROW * index, index })}
          renderItem={({ item }) => (
            <Pressable testID={`ls-row-${item}`} onPress={() => hit(`row${item}`)} style={{ height: ROW, justifyContent: 'center', paddingHorizontal: 16, borderBottomWidth: 1, borderColor: '#eee' }}>
              <Text>row {item}</Text>
            </Pressable>
          )}
        />
      )}
    </View>
  );
}
