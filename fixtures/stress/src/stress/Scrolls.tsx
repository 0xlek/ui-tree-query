import { FlatList, Pressable, ScrollView, Text, View } from 'react-native';
import { hit } from './hits';

const rows = Array.from({ length: 50 }, (_, i) => i);

// A horizontal, snapping ScrollView inside a vertical one, and an inverted FlatList.
export function Scrolls() {
  return (
    <ScrollView testID="sc-v" contentContainerStyle={{ padding: 16, gap: 16 }}>
      {/* 10 cards of 120 + 10 margin = 1300 content in a 300 viewport: max x 1000; snaps every 130 */}
      <ScrollView testID="sc-h" horizontal snapToInterval={130} decelerationRate="fast" style={{ width: 300, flexGrow: 0 }}>
        {Array.from({ length: 10 }, (_, i) => (
          <Pressable key={i} testID={`sc-card-${i}`} onPress={() => hit(`card${i}`)} style={{ width: 120, height: 80, marginRight: 10, backgroundColor: i % 2 ? '#cde' : '#edc' }}>
            <Text>card {i}</Text>
          </Pressable>
        ))}
      </ScrollView>
      {/* inverted: row 0 is at the bottom; scrolling "to the end" reveals the last rows at the top */}
      <FlatList
        testID="sc-inv"
        inverted
        nestedScrollEnabled
        data={rows}
        keyExtractor={(i) => String(i)}
        style={{ height: 200, borderWidth: 1, borderColor: '#ddd' }}
        renderItem={({ item }) => (
          <Pressable testID={`sc-row-${item}`} onPress={() => hit(`row${item}`)} style={{ height: 40, justifyContent: 'center', paddingHorizontal: 10 }}>
            <Text>row {item}</Text>
          </Pressable>
        )}
      />
      <View style={{ height: 900 }} />
    </ScrollView>
  );
}
