import { StyleSheet, Text, View } from 'react-native';

// Alignment with known offsets, for `uitq align`: a card whose badge is 1 pt further in, a row whose
// last gap is 1 pt wider, a stretched centred text whose letters (not its box) are centred, and two
// texts of different sizes on one baseline.
export function AlignFixtures() {
  return (
    <View style={styles.wrap}>
      <View testID="al-card" style={styles.card}>
        <View testID="al-title" style={[styles.bar, { width: 200 }]} />
        <View testID="al-price" style={[styles.bar, { width: 120 }]} />
        <View testID="al-icon" style={styles.icon} />
        <View testID="al-badge" style={[styles.bar, { width: 60, marginLeft: 1 }]} />
      </View>
      <View testID="al-row" style={styles.row}>
        <View style={styles.square} />
        <View style={styles.square} />
        <View style={styles.square} />
        <View style={[styles.square, { marginLeft: 1 }]} />
      </View>
      <View testID="al-centred" style={styles.centred}>
        <Text testID="al-c-text" style={styles.centredText}>Total</Text>
        <View testID="al-c-box" style={[styles.bar, { width: 100 }]} />
      </View>
      <View testID="al-avatars" style={styles.avatars}>
        {[0, 1, 2, 3].map((k) => (
          <View key={k} testID={`al-av-${k}`} style={[styles.avatar, k ? { marginLeft: -8 } : null]} />
        ))}
      </View>
      <View testID="al-baseline" style={styles.baseline}>
        <Text testID="al-b-big" style={{ fontSize: 28 }}>1,240</Text>
        <Text testID="al-b-small" style={{ fontSize: 12 }}>USD</Text>
      </View>
    </View>
  );
}

const styles = StyleSheet.create({
  wrap: { gap: 12, marginVertical: 12 },
  card: { padding: 16, gap: 6, backgroundColor: '#EEF1FF', width: 320 },
  bar: { height: 12, backgroundColor: '#3B5BFD' },
  icon: { width: 24, height: 24, backgroundColor: '#D93A3A' },
  row: { flexDirection: 'row', gap: 8, padding: 4, backgroundColor: '#F4F4F4' },
  square: { width: 40, height: 40, backgroundColor: '#3B5BFD' },
  centred: { width: 300, alignItems: 'center', gap: 6, paddingVertical: 8, backgroundColor: '#F4F4F4' },
  centredText: { alignSelf: 'stretch', textAlign: 'center', fontSize: 20, lineHeight: 32 },
  avatars: { flexDirection: 'row', padding: 4 },
  avatar: { width: 32, height: 32, borderRadius: 16, backgroundColor: '#12A150', borderWidth: 2, borderColor: '#FFFFFF' },
  baseline: { flexDirection: 'row', alignItems: 'baseline', gap: 6, padding: 8, backgroundColor: '#F4F4F4' },
});
