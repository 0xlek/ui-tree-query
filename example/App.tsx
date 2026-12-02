import { useState } from 'react';
import { Pressable, ScrollView, StyleSheet, Text, TextInput, View } from 'react-native';
import { GestureHandlerRootView } from 'react-native-gesture-handler';
import { SafeAreaProvider, SafeAreaView } from 'react-native-safe-area-context';
import Svg, { Circle, G, Line, Rect, Text as SvgText } from 'react-native-svg';
import { BlurView } from 'expo-blur';
import { GlassView } from 'expo-glass-effect';
import { AnimFixtures } from './AnimFixtures';
import { GestureFixtures } from './GestureFixtures';
import { LayerFixtures } from './LayerFixtures';
import { RNGHFixtures } from './RNGHFixtures';
import { AlignFixtures } from './AlignFixtures';

export default function App() {
  const [presses, setPresses] = useState(0);
  const [direct, setDirect] = useState(0);
  const [name, setName] = useState('');
  const [submitted, setSubmitted] = useState('');
  return (
    <GestureHandlerRootView style={{ flex: 1 }}>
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
          {/* Not 'transparent': Android draws color 0 as its default black. */}
          <Text testID="invisible-label" style={{ color: 'rgba(255, 0, 0, 0)' }}>
            Drawn fully transparent: nobody can read it
          </Text>
          <Text testID="nested-text" style={styles.wrapping}>
            To <Text testID="nested-bold" style={styles.bold}>Jordan Lee</Text> · 3310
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
          <TextInput testID="field-secret" secureTextEntry placeholder="Password" placeholderTextColor="#9AA1AE" style={styles.field} />
          <Pressable testID="press-me" onPress={() => setPresses((n) => n + 1)} style={styles.button}>
            <Text testID="press-count">Pressed {presses}</Text>
          </Pressable>
          {/* A closure over the rendered value: only the committed onPress counts right. */}
          <Pressable testID="press-direct" onPress={() => setDirect(direct + 1)} style={styles.button}>
            <Text testID="press-direct-count">Direct {direct}</Text>
          </Pressable>
          {/* Blocks the JS thread for 300 ms with no render: perf's long-task probe sees it. */}
          <Pressable
            testID="block-js"
            onPress={() => {
              const end = Date.now() + 300;
              while (Date.now() < end) {
                // busy
              }
            }}
            style={styles.button}>
            <Text>Block JS</Text>
          </Pressable>
          {/* 20 timers 250 ms apart, each blocking the JS thread 100 ms (a janky loop). */}
          <Pressable
            testID="jank-js"
            onPress={() => {
              for (let i = 0; i < 20; i++) {
                setTimeout(() => {
                  const end = Date.now() + 100;
                  while (Date.now() < end) {
                    // busy
                  }
                }, 250 * i);
              }
            }}
            style={styles.button}>
            <Text>Jank JS</Text>
          </Pressable>
          {/* Blocks the JS thread for 4.5 s: an action sent meanwhile times out and must not run later. */}
          <Pressable testID="js-busy" onPress={() => { const end = Date.now() + 4500; while (Date.now() < end) {} }} style={styles.button}>
            <Text>Busy JS</Text>
          </Pressable>
          <Pressable testID="press-off" disabled onPress={() => setPresses((n) => n + 100)} style={styles.button}>
            <Text>Disabled</Text>
          </Pressable>
          <ScrollView testID="chips" horizontal style={styles.chips} contentContainerStyle={styles.chipsContent}>
            {[0, 1, 2, 3, 4, 5, 6, 7].map((i) => (
              <View key={i} testID={`chip-${i}`} style={styles.chip} />
            ))}
          </ScrollView>
          {/* Styling fixtures: declared vs rendered styles must agree. */}
          <View testID="style-card" style={styles.styleCard}>
            <Text testID="style-text" style={styles.styleText}>Styled</Text>
          </View>
          <View testID="blend-box" style={styles.blendBox} />
          <Svg testID="chart" width={160} height={60} style={styles.chart}>
            <Rect testID="chart-bar" x={10} y={10} width={30} height={40} fill="#12A150" stroke="#0E1726" strokeWidth={2} />
            <Circle testID="chart-dot" cx={80} cy={30} r={12} fill="rgba(59,91,253,0.5)" />
            <Line testID="chart-line" x1={100} y1={50} x2={150} y2={10} stroke="#D93A3A" strokeWidth={3} opacity={0.8} />
            <Line testID="chart-hline" x1={10} y1={55} x2={150} y2={55} stroke="#0E1726" strokeWidth={1} />
            {/* A shape inside a rotated group, and text: their frames come from what is drawn. */}
            <G transform="rotate(45 130 30)">
              <Rect testID="chart-diamond" x={125} y={25} width={10} height={10} fill="#8A94A6" />
            </G>
            <SvgText testID="chart-label" x={60} y={12} fontSize={10} textAnchor="middle" fill="#0E1726">Q1</SvgText>
          </Svg>
          {/* Scaled by its viewBox (2x): a rotated group's child must still land where it is drawn. */}
          <Svg testID="chart2" width={100} height={50} viewBox="0 0 50 25">
            <G transform="rotate(45 25 12.5)">
              <Rect testID="chart2-diamond" x={20} y={7.5} width={10} height={10} fill="#8A94A6" />
            </G>
          </Svg>
          <BlurView testID="blur" intensity={50} tint="dark" style={styles.effect} />
          <GlassView testID="glass" glassEffectStyle="regular" isInteractive tintColor="#3B5BFD" style={styles.effect} />
          <View testID="rotated" style={styles.rotated} />
          <View testID="past-edge" style={styles.pastEdge} />
          <View testID="invisible" style={[styles.box, { opacity: 0 }]} />
          <LayerFixtures />
          <AnimFixtures />
          <GestureFixtures />
          <RNGHFixtures />
          <AlignFixtures />
          <View testID="offscreen" style={styles.offscreen} />
        </ScrollView>
        {/* Pinned to the bottom with no keyboard avoidance: the keyboard covers it. */}
        <TextInput testID="field-bottom" placeholder="Covered by the keyboard" style={[styles.field, styles.bottomField]} />
      </SafeAreaView>
    </SafeAreaProvider>
    </GestureHandlerRootView>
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
  styleCard: {
    margin: 20, padding: 12, alignSelf: 'flex-start', backgroundColor: '#3B5BFD', borderWidth: 2, borderColor: '#0E1726', borderRadius: 12,
    shadowColor: '#000', shadowOpacity: 0.25, shadowRadius: 6, shadowOffset: { width: 0, height: 3 }, elevation: 4, opacity: 0.9,
  },
  styleText: { color: '#FFFFFF', fontSize: 17, fontWeight: '600', letterSpacing: 0.5, lineHeight: 22 },
  blendBox: { width: 60, height: 30, marginLeft: 20, backgroundColor: '#F2994A', mixBlendMode: 'multiply' },
  chart: { marginLeft: 20, marginTop: 10 },
  effect: { width: 120, height: 40, marginLeft: 20, marginTop: 10, borderRadius: 12, overflow: 'hidden' },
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
