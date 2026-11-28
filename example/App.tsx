import { useState } from 'react';
import { Pressable, ScrollView, StyleSheet, Text, TextInput, View } from 'react-native';
import { SafeAreaProvider, SafeAreaView } from 'react-native-safe-area-context';

export default function App() {
  const [presses, setPresses] = useState(0);
  const [name, setName] = useState('');
  const [submitted, setSubmitted] = useState('');
  return (
    <SafeAreaProvider>
      <SafeAreaView style={styles.container}>
        <ScrollView testID="main">
          <Text testID="title" style={styles.header}>
            UI tree fixture
          </Text>
          <View testID="row" style={styles.row}>
            <View testID="box-a" style={[styles.box, { backgroundColor: 'tomato' }]} />
            <View testID="box-b" style={[styles.box, { backgroundColor: 'gold' }]} />
            <View testID="box-c" style={[styles.box, { backgroundColor: 'teal' }]} />
          </View>
          <View testID="clipper" style={styles.clipper}>
            <View testID="clipped-child" style={styles.clippedChild} />
          </View>
          <Text testID="squeezed" numberOfLines={1} style={styles.squeezed}>
            This sentence is far too long to fit into a narrow one-line box
          </Text>
          <View testID="shrink-row" style={styles.shrinkRow}>
            <View testID="shrunk-a" style={styles.shrinkBox} />
            <View testID="shrunk-b" style={styles.shrinkBox} />
          </View>
          <View testID="overflow-parent" style={styles.overflowParent}>
            <View testID="overflow-child" style={styles.overflowChild} />
          </View>
          <Text testID="wrapping" style={styles.wrapping}>
            This text wraps onto several lines but still fits its box
          </Text>
          <Text testID="truncated-2" numberOfLines={2} style={styles.wrapping}>
            This one is limited to two lines so the rest of this rather long sentence gets cut off at the end
          </Text>
          <Text testID="padded-fits" style={styles.padded}>
            Padding shrinks the room for this text
          </Text>
          <Text testID="padded-cut" numberOfLines={2} style={styles.padded}>
            Padding shrinks the room so this longer sentence no longer fits in two lines
          </Text>
          <Text testID="clip-mode" numberOfLines={1} ellipsizeMode="clip" style={styles.wrapping}>
            Clipped without an ellipsis because ellipsizeMode is clip
          </Text>
          <Text testID="height-cut" style={[styles.wrapping, { height: 20 }]}>
            No numberOfLines here, the fixed height cuts the second line off
          </Text>
          <Text testID="nested-text" style={styles.wrapping}>
            To <Text style={styles.bold}>Jordan Lee</Text> · 3310
          </Text>
          <TextInput
            testID="field-name"
            value={name}
            onChangeText={setName}
            onSubmitEditing={() => setSubmitted(name)}
            placeholder="Your name"
            style={styles.field}
          />
          <Text testID="field-echo" style={styles.wrapping}>Name: {name}</Text>
          <Text testID="field-submitted" style={styles.wrapping}>Submitted: {submitted}</Text>
          <TextInput testID="field-secret" secureTextEntry placeholder="Password" style={styles.field} />
          <Pressable testID="press-me" onPress={() => setPresses((n) => n + 1)} style={styles.button}>
            <Text testID="press-count">Pressed {presses}</Text>
          </Pressable>
          <ScrollView testID="chips" horizontal style={styles.chips} contentContainerStyle={styles.chipsContent}>
            {[0, 1, 2, 3, 4, 5, 6, 7].map((i) => (
              <View key={i} testID={`chip-${i}`} style={styles.chip} />
            ))}
          </ScrollView>
          <View testID="rotated" style={styles.rotated} />
          <View testID="past-edge" style={styles.pastEdge} />
          <View testID="invisible" style={[styles.box, { opacity: 0 }]} />
          <View testID="offscreen" style={styles.offscreen} />
        </ScrollView>
        {/* Pinned to the bottom with no keyboard avoidance: the keyboard covers it. */}
        <TextInput testID="field-bottom" placeholder="Covered by the keyboard" style={[styles.field, styles.bottomField]} />
      </SafeAreaView>
    </SafeAreaProvider>
  );
}

const styles = StyleSheet.create({
  container: { flex: 1, backgroundColor: '#eee' },
  header: { fontSize: 24, margin: 20 },
  row: { flexDirection: 'row', gap: 10, paddingHorizontal: 20 },
  box: { width: 80, height: 80, borderRadius: 8 },
  clipper: { margin: 20, width: 100, height: 60, overflow: 'hidden', backgroundColor: '#ccc' },
  clippedChild: { width: 200, height: 40, backgroundColor: 'purple' },
  squeezed: { width: 120, marginHorizontal: 20, fontSize: 16 },
  shrinkRow: { flexDirection: 'row', width: 200, margin: 20, gap: 10 },
  shrinkBox: { width: 150, height: 30, flexShrink: 1, backgroundColor: 'orange' },
  overflowParent: { width: 100, height: 40, marginHorizontal: 20, backgroundColor: '#bbb' },
  overflowChild: { width: 160, height: 20, backgroundColor: 'navy' },
  wrapping: { width: 160, marginHorizontal: 20, marginTop: 20, fontSize: 16 },
  padded: { width: 200, padding: 24, marginHorizontal: 20, marginTop: 20, fontSize: 16, backgroundColor: '#dde' },
  bold: { fontWeight: '700' },
  field: { marginHorizontal: 20, marginTop: 20, height: 40, paddingHorizontal: 10, borderWidth: 1, borderColor: '#999', borderRadius: 6, backgroundColor: '#fff', fontSize: 16 },
  bottomField: { position: 'absolute', left: 0, right: 0, bottom: 16 },
  button: { marginHorizontal: 20, marginTop: 20, padding: 12, borderRadius: 8, backgroundColor: '#cde', alignSelf: 'flex-start' },
  chips: { marginTop: 20, height: 40 },
  chipsContent: { gap: 10, paddingHorizontal: 20 },
  chip: { width: 120, height: 40, borderRadius: 20, backgroundColor: '#9ab' },
  rotated: { width: 60, height: 60, margin: 30, backgroundColor: 'crimson', transform: [{ rotate: '45deg' }] },
  pastEdge: { width: 200, height: 30, marginLeft: 300, marginTop: 20, backgroundColor: 'green' },
  offscreen: {
    position: 'absolute',
    left: -500,
    top: 0,
    width: 50,
    height: 50,
    backgroundColor: 'red',
  },
});
