import { ScrollView, Text, View } from 'react-native';

const long = 'The quick brown fox jumps over the lazy dog again and again';

// Text whose fit is known from its style.
export function TextFit() {
  return (
    <ScrollView contentContainerStyle={{ padding: 16, gap: 14 }}>
      {/* lineHeight 12 under fontSize 24: each line box is 12 tall, so the glyphs overflow it */}
      <View style={{ width: 200 }}>
        <Text testID="tf-tight" style={{ fontSize: 24, lineHeight: 12 }}>
          Tight lines here
        </Text>
      </View>
      {/* letterSpacing 6 pushes a 10-letter word past 120 pt: it must be truncated */}
      <View style={{ width: 120 }}>
        <Text testID="tf-spaced" numberOfLines={1} style={{ fontSize: 16, letterSpacing: 6 }}>
          Spaciousss
        </Text>
      </View>
      {/* middle and head ellipsis */}
      <View style={{ width: 160 }}>
        <Text testID="tf-mid" numberOfLines={1} ellipsizeMode="middle" style={{ fontSize: 14 }}>
          {long}
        </Text>
      </View>
      <View style={{ width: 160 }}>
        <Text testID="tf-head" numberOfLines={1} ellipsizeMode="head" style={{ fontSize: 14 }}>
          {long}
        </Text>
      </View>
      {/* 2 lines of nested runs, truncated */}
      <View style={{ width: 180 }}>
        <Text testID="tf-nested" numberOfLines={2} style={{ fontSize: 14 }}>
          Start <Text style={{ fontWeight: '700' }}>bold middle part that goes on</Text> and <Text style={{ fontStyle: 'italic' }}>an italic tail that is long enough to cut</Text>
        </Text>
      </View>
      {/* a row with a shrinking label and a fixed 100 pt value: the label must truncate */}
      <View testID="tf-row" style={{ width: 220, flexDirection: 'row' }}>
        <Text testID="tf-label" numberOfLines={1} style={{ flexShrink: 1, fontSize: 15 }}>
          A rather long label that will not fit
        </Text>
        <Text testID="tf-value" style={{ width: 100, fontSize: 15, textAlign: 'right' }}>
          $1,234.56
        </Text>
      </View>
      {/* a row whose label does NOT shrink: it pushes the value out of the 220 pt row */}
      <View testID="tf-row2" style={{ width: 220, flexDirection: 'row' }}>
        <Text testID="tf-label2" numberOfLines={1} style={{ flexShrink: 0, fontSize: 15 }}>
          A rather long label that will not fit
        </Text>
        <Text testID="tf-value2" style={{ width: 100, fontSize: 15, textAlign: 'right' }}>
          $1,234.56
        </Text>
      </View>
      {/* fits exactly: short text in a wide box */}
      <View style={{ width: 300 }}>
        <Text testID="tf-ok" numberOfLines={1} style={{ fontSize: 15 }}>
          Short
        </Text>
      </View>
    </ScrollView>
  );
}
