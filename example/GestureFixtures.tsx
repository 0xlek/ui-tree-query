import { useRef, useState } from 'react';
import { GestureResponderEvent, Modal, Platform, Pressable, ScrollView, StyleSheet, Text, TextInput, View } from 'react-native';

// Ground truth for native gestures: the pad records what JS receives from the platform's touch
// events (fingers, positions, timestamps) and shows a summary the e2e test compares with the plan.
// It holds the responder so the surrounding ScrollView does not take the gesture.
type Log = {
  starts: number;
  ends: number;
  maxFingers: number;
  moves: number;
  firstSpread: number | null;
  lastSpread: number | null;
  firstX: number | null;
  firstY: number | null;
  lastX: number | null;
  lastY: number | null;
  firstT: number | null;
  lastT: number | null;
  tapGaps: number[];
};

const empty = (): Log => ({
  starts: 0, ends: 0, maxFingers: 0, moves: 0, firstSpread: null, lastSpread: null,
  firstX: null, firstY: null, lastX: null, lastY: null, firstT: null, lastT: null, tapGaps: [],
});

export function GestureFixtures() {
  const log = useRef<Log>(empty());
  const lastEnd = useRef<number | null>(null);
  const [text, setText] = useState(JSON.stringify(empty()));
  const [zoomKey, setZoomKey] = useState(0);
  const [modal, setModal] = useState(false);
  const [sheet, setSheet] = useState(false);
  const spread = (e: GestureResponderEvent) => {
    const t = e.nativeEvent.touches;
    return t.length >= 2 ? Math.hypot(t[1].pageX - t[0].pageX, t[1].pageY - t[0].pageY) : null;
  };
  const record = (e: GestureResponderEvent, kind: 'start' | 'move' | 'end') => {
    const l = log.current;
    const n = e.nativeEvent;
    const fingers = n.touches.length;
    l.maxFingers = Math.max(l.maxFingers, fingers);
    const s = spread(e);
    if (s !== null) {
      if (l.firstSpread === null) l.firstSpread = s;
      l.lastSpread = s;
    }
    if (kind === 'start') {
      l.starts++;
      if (l.firstT === null) { l.firstT = n.timestamp; l.firstX = n.pageX; l.firstY = n.pageY; }
      if (lastEnd.current !== null && fingers === 1) l.tapGaps.push(Math.round(n.timestamp - lastEnd.current));
    }
    if (kind === 'move') l.moves++;
    if (kind === 'end') {
      l.ends++;
      lastEnd.current = n.timestamp;
    }
    if (kind !== 'start' || l.lastT === null) { l.lastX = n.pageX; l.lastY = n.pageY; }
    l.lastT = n.timestamp;
    setText(JSON.stringify(l));
  };
  return (
    <View style={styles.wrap}>
      <View
        testID="gesture-pad"
        style={styles.pad}
        onStartShouldSetResponder={() => true}
        onMoveShouldSetResponder={() => true}
        onResponderTerminationRequest={() => false}
        onTouchStart={(e) => record(e, 'start')}
        onTouchMove={(e) => record(e, 'move')}
        onTouchEnd={(e) => record(e, 'end')}
      >
        <Text style={styles.padText}>Gesture pad</Text>
      </View>
      <Text
        testID="gesture-reset"
        style={styles.reset}
        onPress={() => {
          log.current = empty();
          lastEnd.current = null;
          setText(JSON.stringify(empty()));
          setZoomKey((k) => k + 1);  // a new zoom view, at 1x
        }}
      >
        Reset
      </Text>
      <Text testID="gesture-log" style={styles.log}>{text}</Text>
      {/* A double tap on a word selects it: the platform's own double-tap recognizer. */}
      <TextInput testID="gesture-words" style={styles.words} defaultValue="alpha bravo charlie" autoCorrect={false} />
      {/* A sliding Modal (its own window on Android) with a view a trace watches. */}
      <Pressable testID="modal-open" onPress={() => setModal(true)} style={styles.modalButton}>
        <Text>Open modal</Text>
      </Pressable>
      <Modal visible={modal} animationType="slide" onRequestClose={() => setModal(false)}>
        <View style={styles.modalBody}>
          <View testID="modal-box" style={styles.modalBox} />
          <TextInput testID="modal-field" placeholder="In the modal" style={styles.modalField} />
          <Pressable testID="modal-close" onPress={() => setModal(false)} style={styles.modalButton}>
            <Text>Close</Text>
          </Pressable>
        </View>
      </Modal>
      {/* A page sheet (iOS: inset 47 pt from the top by the platform, dismissed by a drag down). */}
      <Pressable testID="sheet-open" onPress={() => setSheet(true)} style={styles.modalButton}>
        <Text>Open sheet</Text>
      </Pressable>
      <Modal visible={sheet} animationType="slide" presentationStyle="pageSheet" onRequestClose={() => setSheet(false)}>
        <View testID="sheet-body" style={styles.modalBody}>
          <View testID="sheet-box" style={styles.modalBox} />
        </View>
      </Modal>
      {/* iOS: a pinch zooms this scroll view (UIScrollView's own pinch recognizer). */}
      {Platform.OS === 'ios' ? (
        <ScrollView key={zoomKey} testID="gesture-zoom" style={styles.zoom} maximumZoomScale={4} minimumZoomScale={1} bouncesZoom={false}>
          <View style={styles.zoomContent} />
        </ScrollView>
      ) : null}
    </View>
  );
}

const styles = StyleSheet.create({
  wrap: { padding: 20, gap: 8 },
  pad: { height: 260, borderRadius: 16, backgroundColor: '#E8ECFF', alignItems: 'center', justifyContent: 'center' },
  padText: { color: '#3B5BFD', fontWeight: '600' },
  reset: { alignSelf: 'flex-start', padding: 8, color: '#3B5BFD' },
  log: { fontSize: 9, color: '#555' },
  words: { height: 44, borderWidth: 1, borderColor: '#ccc', borderRadius: 8, paddingHorizontal: 12, fontSize: 18 },
  zoom: { height: 200, backgroundColor: '#F4F5F7' },
  modalButton: { alignSelf: 'flex-start', padding: 10, backgroundColor: '#E8ECFF', borderRadius: 8 },
  modalBody: { flex: 1, paddingTop: 120, alignItems: 'center', gap: 20, backgroundColor: '#FFFFFF' },
  modalBox: { width: 120, height: 120, borderRadius: 16, backgroundColor: '#12A150' },
  modalField: { width: 200, height: 40, borderWidth: 1, borderColor: '#9AA1AE', paddingHorizontal: 8 },
  zoomContent: { width: 300, height: 180, backgroundColor: '#12A150' },
});
