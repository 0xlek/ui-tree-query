import { Pressable, Text, View } from 'react-native';
import { hit } from './hits';

const btn = { padding: 10, backgroundColor: '#eee', alignSelf: 'flex-start' as const };

// Hidden from screen readers, but still drawn and still pressable by a finger.
// Font scaling: a normal text, one that ignores the system size, and one capped at 1.2×,
// each 16 pt, plus a one-line label in a 150 pt box that must truncate when the font grows.
export function A11y() {
  return (
    <View style={{ padding: 12, gap: 10 }}>
      <View testID="ax-hidden-ios" accessibilityElementsHidden>
        <Pressable testID="ax-h-btn" accessibilityRole="button" onPress={() => hit('hiddenIos')} style={btn}>
          <Text>hidden (iOS prop)</Text>
        </Pressable>
      </View>
      <View testID="ax-nohide" importantForAccessibility="no-hide-descendants">
        <Pressable testID="ax-n-btn" accessibilityRole="button" onPress={() => hit('noHide')} style={btn}>
          <Text>hidden (Android prop)</Text>
        </Pressable>
      </View>
      <Pressable testID="ax-aria" aria-hidden accessibilityRole="button" onPress={() => hit('aria')} style={btn}>
        <Text>aria-hidden</Text>
      </Pressable>
      <Pressable testID="ax-plain" accessibilityRole="button" onPress={() => hit('plain')} style={btn}>
        <Text>plain</Text>
      </Pressable>

      <Text testID="ax-scaled" style={{ fontSize: 16 }}>Scaled 16</Text>
      <Text testID="ax-fixed" allowFontScaling={false} style={{ fontSize: 16 }}>
        Fixed 16
      </Text>
      <Text testID="ax-capped" maxFontSizeMultiplier={1.2} style={{ fontSize: 16 }}>
        Capped 16
      </Text>
      <View style={{ width: 150 }}>
        <Text testID="ax-label" numberOfLines={1} style={{ fontSize: 16 }}>
          Monthly statement
        </Text>
      </View>
    </View>
  );
}
