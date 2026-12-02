import { ScrollView, Text, View } from 'react-native';
import { hit } from './hits';

const long = 'W'.repeat(400);

export function Texts() {
  return (
    <ScrollView testID="tx-scroll" contentContainerStyle={{ padding: 16, gap: 14 }}>
      {/* the inner link is a nested run with its own onPress; the outer text has one too */}
      <Text testID="tx-outer" onPress={() => hit('outer')} style={{ fontSize: 18 }}>
        Tap the{' '}
        <Text testID="tx-link" onPress={() => hit('link')} style={{ color: '#06c', textDecorationLine: 'underline' }}>
          nested link
        </Text>{' '}
        or the rest of this sentence, which wraps onto a second line.
      </Text>
      {/* deep nesting of runs: the innermost run is the only pressable one */}
      <Text testID="tx-deep" style={{ fontSize: 16 }}>
        a <Text style={{ fontWeight: '700' }}>b <Text style={{ fontStyle: 'italic' }}>c <Text testID="tx-deep-run" onPress={() => hit('deepRun')} style={{ color: '#c06' }}>deep</Text> d</Text> e</Text> f
      </Text>
      <Text testID="tx-emoji" style={{ fontSize: 22, width: 160 }}>
        👨‍👩‍👧‍👦🇺🇸🏳️‍🌈 ok 👍🏽
      </Text>
      <View testID="tx-rtl-box" style={{ width: 300, backgroundColor: '#f4f4f4' }}>
        <Text testID="tx-rtl" style={{ writingDirection: 'rtl', textAlign: 'right', fontSize: 18 }}>
          مرحبا بالعالم
        </Text>
      </View>
      <Text testID="tx-mixed" style={{ fontSize: 18 }}>
        Total: <Text testID="tx-mixed-rtl">١٢٣٫٤٥ ر.س</Text> paid
      </Text>
      {/* one 400-letter word: truncated to one line, then free to wrap */}
      <View style={{ width: 200 }}>
        <Text testID="tx-long1" numberOfLines={1} style={{ fontSize: 14 }}>
          {long}
        </Text>
      </View>
      <View style={{ width: 200 }}>
        <Text testID="tx-long" style={{ fontSize: 14 }}>
          {long}
        </Text>
      </View>
      <Text testID="tx-empty" style={{ fontSize: 14 }}>
        {''}
      </Text>
      <View style={{ width: 120, height: 30 }}>
        <Text testID="tx-fit" numberOfLines={1} adjustsFontSizeToFit style={{ fontSize: 30 }}>
          Shrink this long label
        </Text>
      </View>
      {/* text in a box too small for it, overflow visible: it spills out */}
      <View testID="tx-spill-box" style={{ width: 80, height: 20, backgroundColor: '#fee' }}>
        <Text testID="tx-spill" style={{ fontSize: 14, width: 200 }}>
          This text is wider than its box
        </Text>
      </View>
      <Text testID="tx-zw" style={{ fontSize: 16 }}>
        {'zero​width​joins­soft line para'}
      </Text>
    </ScrollView>
  );
}
