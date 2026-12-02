import { useLocalSearchParams } from 'expo-router';
import { DevSettings, I18nManager, Pressable, StyleSheet, Text, View } from 'react-native';
import { SafeAreaView } from 'react-native-safe-area-context';
import { hitsText, renders, resetHits, useHits } from '../stress/hits';
import { Geo } from '../stress/Geo';
import { Texts } from '../stress/Texts';
import { Lists } from '../stress/Lists';
import { Overlays } from '../stress/Overlays';
import { Anims } from '../stress/Anims';
import { Storm } from '../stress/Storm';
import { Keys } from '../stress/Keys';
import { Gestures } from '../stress/Gestures';
import { Visuals } from '../stress/Visuals';
import { MemoCtx } from '../stress/MemoCtx';
import { Layouts } from '../stress/Layouts';
import { Scrolls } from '../stress/Scrolls';
import { ZOrder } from '../stress/ZOrder';
import { Typing } from '../stress/Typing';
import { TextFit } from '../stress/TextFit';
import { Sticky } from '../stress/Sticky';
import { Concurrent } from '../stress/Concurrent';
import { Sheets } from '../stress/Sheets';
import { A11y } from '../stress/A11y';
import { DarkMode } from '../stress/DarkMode';

// Screens built only to stress uitq: financesample://stress?m=geo|text|list|overlay|anim|storm|keys
const modes: Record<string, () => React.JSX.Element> = {
  geo: Geo,
  text: Texts,
  list: Lists,
  overlay: Overlays,
  anim: Anims,
  storm: Storm,
  keys: Keys,
  gest: Gestures,
  vis: Visuals,
  memo: MemoCtx,
  lay: Layouts,
  scr: Scrolls,
  z: ZOrder,
  ty: Typing,
  tf: TextFit,
  stk: Sticky,
  cx: Concurrent,
  sheet: Sheets,
  ax: A11y,
  dm: DarkMode,
};

function Hits() {
  const h = useHits();
  return (
    <Text testID="stress-hits" style={styles.hits}>
      {h || '-'}
    </Text>
  );
}

export default function StressScreen() {
  const { m = 'geo' } = useLocalSearchParams<{ m?: string }>();
  const Mode = modes[m] ?? Geo;
  return (
    <SafeAreaView style={styles.root} edges={['top', 'bottom']}>
      <View style={styles.bar}>
        <Text testID="stress-mode" style={styles.mode}>
          {m}
        </Text>
        <Pressable testID="stress-reset" onPress={resetHits} style={styles.btn}>
          <Text>reset</Text>
        </Pressable>
        {/* dev-only: flip the whole app's layout direction and reload (for uitq RTL checks) */}
        <Pressable
          testID="stress-rtl"
          onPress={() => {
            I18nManager.allowRTL(true);
            I18nManager.forceRTL(!I18nManager.isRTL);
            DevSettings.reload();
          }}
          style={styles.btn}
        >
          <Text>{I18nManager.isRTL ? 'ltr' : 'rtl'}</Text>
        </Pressable>
        <Pressable
          testID="stress-renders"
          onPress={() => console.log('[stress] renders', JSON.stringify(renders), hitsText())}
          style={styles.btn}
        >
          <Text>log</Text>
        </Pressable>
      </View>
      <Hits />
      <View style={styles.body}>
        <Mode key={m} />
      </View>
    </SafeAreaView>
  );
}

const styles = StyleSheet.create({
  root: { flex: 1, backgroundColor: '#fff' },
  bar: { flexDirection: 'row', alignItems: 'center', height: 36, paddingHorizontal: 8, gap: 8 },
  mode: { fontSize: 16, fontWeight: '600', flex: 1 },
  btn: { paddingHorizontal: 10, paddingVertical: 6, backgroundColor: '#eee', borderRadius: 6 },
  hits: { fontSize: 11, paddingHorizontal: 8, height: 28 },
  body: { flex: 1 },
});
