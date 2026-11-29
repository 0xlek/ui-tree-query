import { useState } from 'react';
import { Image, Pressable, StyleSheet, Text, View } from 'react-native';

// Z-order and touch fixtures:
// - z-toast is drawn before z-header and sits partly under it; z-hidden is entirely under it.
// - z-a declares zIndex 2, z-b has elevation 6: Android draws z-b on top (elevation wins), iOS z-a.
// - z-scrim is a translucent overlay that lets touches through (pointerEvents="none").
// - press-card / press-card-button: nested Pressables; the button gets its own presses.
// - steal-card captures every touch (onStartShouldSetResponderCapture), so its button never gets one.
// - slop-dot is 24 pt with hitSlop 16: touches just outside it still reach it, not slop-row.
// - press-disabled is disabled: it refuses touches, which is not a conflict.
// - mount-late mounts late-box, for traces that must pick up views mounted after they start.
export function LayerFixtures() {
  const [counts, setCounts] = useState({ card: 0, button: 0, steal: 0, stealButton: 0 });
  const [slop, setSlop] = useState({ row: 0, dot: 0 });
  const [late, setLate] = useState(false);
  const bump = (k: keyof typeof counts) => () => setCounts((c) => ({ ...c, [k]: c[k] + 1 }));
  return (
    <View style={styles.wrap}>
      <View testID="z-stage" style={styles.stage}>
        <View testID="z-toast" style={styles.toast}>
          <Text style={styles.toastText}>Saved</Text>
        </View>
        <View testID="z-hidden" style={styles.hidden} />
        <View testID="z-header" style={styles.header} />
        <View testID="z-a" style={[styles.square, styles.zA]} />
        <View testID="z-b" style={[styles.square, styles.zB]} />
        <View testID="z-scrim" pointerEvents="none" style={styles.scrim} />
      </View>
      <Pressable testID="press-card" onPress={bump('card')} style={({ pressed }) => [styles.card, pressed && styles.cardPressed]}>
        <Text>Card</Text>
        <Pressable testID="press-card-button" onPress={bump('button')} style={({ pressed }) => [styles.button, pressed && styles.buttonPressed]}>
          <Text style={styles.buttonText}>Button</Text>
        </Pressable>
      </Pressable>
      <View
        testID="steal-card"
        style={styles.card}
        onStartShouldSetResponderCapture={() => true}
        onResponderGrant={() => {}}
        onResponderRelease={bump('steal')}
      >
        <Text>Capturing card</Text>
        <Pressable testID="steal-card-button" onPress={bump('stealButton')} style={({ pressed }) => [styles.button, pressed && styles.buttonPressed]}>
          <Text style={styles.buttonText}>Button</Text>
        </Pressable>
      </View>
      <Pressable testID="slop-row" onPress={() => setSlop((c) => ({ ...c, row: c.row + 1 }))} style={styles.slopRow}>
        <Text>Row</Text>
        <Pressable testID="slop-dot" hitSlop={16} onPress={() => setSlop((c) => ({ ...c, dot: c.dot + 1 }))} style={styles.dot} />
      </Pressable>
      <View style={styles.inline}>
        <Pressable testID="press-disabled" disabled onPress={() => {}} style={styles.button}>
          <Text style={styles.buttonText}>Disabled</Text>
        </Pressable>
        <Pressable testID="mount-late" onPress={() => setLate((v) => !v)} style={styles.button}>
          <Text style={styles.buttonText}>{late ? 'Unmount' : 'Mount'}</Text>
        </Pressable>
        {late ? <View testID="late-box" style={styles.lateBox} /> : null}
      </View>
      {/* A photo (an opaque JPEG, cover-filled) drawn over a label: the label is hidden. */}
      <View style={styles.photoStage}>
        <Text testID="under-photo" style={styles.underPhoto}>Price $24.00</Text>
        <Image testID="photo-cover" source={require('./assets/cover.jpg')} resizeMode="cover" style={styles.photo} />
      </View>
      {/* Text truncation both platforms must agree on: one line stretched to a 48 pt row, and a title
          that fits once its font shrinks. */}
      <View style={styles.titleRow}>
        <View style={styles.avatar} />
        <Text testID="title-stretched" numberOfLines={1} style={styles.title}>A long title that needs two lines here</Text>
      </View>
      <Text testID="title-shrunk" numberOfLines={1} adjustsFontSizeToFit style={styles.shrunk}>Shrinks to fit this box</Text>
      <Text testID="slop-counts">{`row ${slop.row} dot ${slop.dot}`}</Text>
      <Text testID="press-counts">{`card ${counts.card} button ${counts.button} steal ${counts.steal} steal-button ${counts.stealButton}`}</Text>
    </View>
  );
}

const styles = StyleSheet.create({
  wrap: { padding: 20, gap: 12 },
  stage: { height: 180, backgroundColor: '#F4F5F7' },
  toast: { position: 'absolute', left: 20, right: 20, top: 30, height: 48, borderRadius: 12, backgroundColor: '#0E1726', justifyContent: 'center', paddingHorizontal: 16 },
  toastText: { color: '#FFFFFF', fontWeight: '600' },
  hidden: { position: 'absolute', left: 300, top: 8, width: 30, height: 30, backgroundColor: '#D93A3A' },
  header: { position: 'absolute', left: 0, right: 0, top: 0, height: 60, backgroundColor: '#FFFFFF' },
  square: { position: 'absolute', top: 100, width: 70, height: 60 },
  zA: { left: 20, zIndex: 2, backgroundColor: '#D93A3A' },
  zB: { left: 60, elevation: 6, backgroundColor: '#12A150' },
  scrim: { position: 'absolute', left: 160, top: 90, width: 120, height: 80, backgroundColor: 'rgba(14,23,38,0.4)' },
  card: { padding: 16, borderRadius: 16, backgroundColor: '#FFFFFF', gap: 10 },
  cardPressed: { opacity: 0.6 },
  button: { alignSelf: 'flex-start', paddingHorizontal: 16, paddingVertical: 10, borderRadius: 10, backgroundColor: '#3B5BFD' },
  buttonPressed: { backgroundColor: '#2A44D0' },
  buttonText: { color: '#FFFFFF', fontWeight: '600' },
  slopRow: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', padding: 16, borderRadius: 16, backgroundColor: '#FFFFFF' },
  dot: { width: 24, height: 24, borderRadius: 12, backgroundColor: '#12A150' },
  inline: { flexDirection: 'row', gap: 12, alignItems: 'center' },
  titleRow: { flexDirection: 'row', width: 248, height: 48, gap: 8 },
  photoStage: { height: 80, width: 240 },
  underPhoto: { position: 'absolute', left: 20, top: 30, fontSize: 16 },
  photo: { position: 'absolute', left: 0, top: 0, width: 240, height: 80 },
  avatar: { width: 40, height: 48, borderRadius: 20, backgroundColor: '#E8ECFF' },
  title: { width: 200, fontSize: 16 },
  shrunk: { width: 200, fontSize: 24 },
  lateBox: { width: 40, height: 40, borderRadius: 8, backgroundColor: '#D93A3A' },
});
