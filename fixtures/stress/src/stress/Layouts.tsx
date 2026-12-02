import { ScrollView, Text, View } from 'react-native';

const cell = (bg: string) => ({ height: 40, backgroundColor: bg });

// Layouts with known positions for `uitq align`.
export function Layouts() {
  return (
    <ScrollView contentContainerStyle={{ padding: 16, gap: 18 }}>
      {/* wrap grid: 300 wide, 90-wide items, gap 15 -> columns at x 0, 105, 210 (right edge 300) */}
      <View testID="ly-grid" style={{ width: 300, flexDirection: 'row', flexWrap: 'wrap', gap: 15 }}>
        {[0, 1, 2, 3, 4, 5, 6].map((i) => (
          <View key={i} testID={`ly-g-${i}`} style={[cell('#cde'), { width: 90 }]} />
        ))}
      </View>
      {/* RTL row: items start at the right edge: 250..300, 190..240, 130..180 */}
      <View testID="ly-rtl" style={{ width: 300, flexDirection: 'row', direction: 'rtl', gap: 10, backgroundColor: '#f6f6f6' }}>
        {[0, 1, 2].map((i) => (
          <View key={i} testID={`ly-r-${i}`} style={[cell('#edc'), { width: 50 }]} />
        ))}
      </View>
      {/* thirds of 301 pt: 100.333 each, so pixel rounding differs per child */}
      <View testID="ly-thirds" style={{ width: 301, flexDirection: 'row' }}>
        {[0, 1, 2].map((i) => (
          <View key={i} testID={`ly-t-${i}`} style={[cell(['#fcc', '#cfc', '#ccf'][i]), { width: '33.333%' }]} />
        ))}
      </View>
      {/* space-between: equal gaps of (300 - 3*60) / 2 = 60 */}
      <View testID="ly-between" style={{ width: 300, flexDirection: 'row', justifyContent: 'space-between' }}>
        {[0, 1, 2].map((i) => (
          <View key={i} testID={`ly-b-${i}`} style={[cell('#dcd'), { width: 60 }]} />
        ))}
      </View>
      {/* baseline row: 12 pt and 28 pt text share a baseline */}
      <View testID="ly-base" style={{ flexDirection: 'row', alignItems: 'baseline', gap: 8 }}>
        <Text testID="ly-small" style={{ fontSize: 12 }}>
          Small
        </Text>
        <Text testID="ly-big" style={{ fontSize: 28 }}>
          Big
        </Text>
      </View>
      {/* centred column where one child is off by 1 pt on purpose (marginLeft 2 on a centred child) */}
      <View testID="ly-center" style={{ width: 300, alignItems: 'center', gap: 6 }}>
        <View testID="ly-c-0" style={[cell('#ddd'), { width: 100 }]} />
        <View testID="ly-c-1" style={[cell('#ddd'), { width: 160 }]} />
        <View testID="ly-c-2" style={[cell('#ddd'), { width: 120, marginLeft: 2 }]} />
      </View>
    </ScrollView>
  );
}
