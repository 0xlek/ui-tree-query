import { Pressable, Text, View } from 'react-native';
import { hit } from './hits';

const abs = (l: number, t: number, bg: string) => ({ position: 'absolute' as const, left: l, top: t, width: 120, height: 80, backgroundColor: bg });

// z-a (elevation 8) comes first and z-b (no elevation) after it; they overlap in 80..140 x 50..100.
// Android draws z-a over z-b because of elevation, iOS draws z-b on top.
// z-c (zIndex 2) comes first and z-d (zIndex 1) after it; z-c is on top on both platforms.
export function ZOrder() {
  return (
    <View testID="z-root" style={{ height: 400 }}>
      <Pressable testID="z-a" onPress={() => hit('a')} style={[abs(20, 20, '#f99'), { elevation: 8 }]}>
        <Text>A elev 8</Text>
      </Pressable>
      <Pressable testID="z-b" onPress={() => hit('b')} style={abs(80, 50, '#99f')}>
        <Text>B later</Text>
      </Pressable>
      <Pressable testID="z-c" onPress={() => hit('c')} style={[abs(20, 200, '#9f9'), { zIndex: 2 }]}>
        <Text>C z2</Text>
      </Pressable>
      <Pressable testID="z-d" onPress={() => hit('d')} style={[abs(80, 230, '#fc6'), { zIndex: 1 }]}>
        <Text>D z1</Text>
      </Pressable>
    </View>
  );
}
