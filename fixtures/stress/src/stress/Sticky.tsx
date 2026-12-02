import { Pressable, ScrollView, Text, View } from 'react-native';
import { hit } from './hits';

// A translucent sticky header (index 0) and an absolute toast over a scroll view of 40 rows of 44 pt.
// Rows that scroll under the header or the toast are visible through or around them, but a finger
// there hits the header or the toast, not the row.
export function Sticky() {
  return (
    <View testID="stk-root" style={{ flex: 1 }}>
      <ScrollView testID="stk-scroll" stickyHeaderIndices={[0]}>
        <View testID="stk-header" style={{ height: 60, backgroundColor: 'rgba(255,255,255,0.6)', flexDirection: 'row', alignItems: 'center', paddingHorizontal: 12 }}>
          <Pressable testID="stk-header-btn" onPress={() => hit('headerBtn')} style={{ padding: 6, backgroundColor: '#ddd' }}>
            <Text>filter</Text>
          </Pressable>
        </View>
        {Array.from({ length: 40 }, (_, i) => (
          <Pressable key={i} testID={`stk-row-${i}`} onPress={() => hit(`row${i}`)} style={{ height: 44, justifyContent: 'center', paddingHorizontal: 16, backgroundColor: i % 2 ? '#f4f8ff' : '#fff' }}>
            <Text>row {i}</Text>
          </Pressable>
        ))}
      </ScrollView>
      <Pressable testID="stk-toast" onPress={() => hit('toast')} style={{ position: 'absolute', left: 20, right: 20, bottom: 20, height: 50, borderRadius: 10, backgroundColor: 'rgba(30,30,30,0.85)', justifyContent: 'center', paddingHorizontal: 12 }}>
        <Text style={{ color: '#fff' }}>Saved</Text>
      </Pressable>
    </View>
  );
}
