import { Pressable, Text, View } from 'react-native';
import { hit } from './hits';

const box = (bg: string) => ({ backgroundColor: bg, justifyContent: 'center' as const, alignItems: 'center' as const });

// Every element is absolute inside geo-root, so its true on-screen box follows from these numbers
// plus geo-root's own origin.
export function Geo() {
  return (
    <View testID="geo-root" style={{ height: 600, position: 'relative' }}>
      {/* 100x40 at (40,40), rotated 45deg about its centre (90,60): visual box 40.5..139.5 x 10.5..109.5 */}
      <Pressable
        testID="geo-rot"
        onPress={() => hit('rot')}
        style={[box('#f99'), { position: 'absolute', left: 40, top: 40, width: 100, height: 40, transform: [{ rotate: '45deg' }] }]}
      >
        <Text>rot</Text>
      </Pressable>
      {/* 50x50 at (200,40), scale 2 about (225,65): visual 175..275 x 15..115 */}
      <Pressable
        testID="geo-scale"
        onPress={() => hit('scale')}
        style={[box('#9f9'), { position: 'absolute', left: 200, top: 40, width: 50, height: 50, transform: [{ scale: 2 }] }]}
      >
        <Text>scale</Text>
      </Pressable>
      {/* 80x40 at (40,150), skewX 30deg: x shifts by +-tan30*20 = +-11.5 at the edges: visual 28.5..131.5 x 150..190 */}
      <Pressable
        testID="geo-skew"
        onPress={() => hit('skew')}
        style={[box('#99f'), { position: 'absolute', left: 40, top: 150, width: 80, height: 40, transform: [{ skewX: '30deg' }] }]}
      >
        <Text>skew</Text>
      </Pressable>
      {/* zero-size parent at (200,150); its child 60x30 overflows it at (200,150) */}
      <View testID="geo-zero" style={{ position: 'absolute', left: 200, top: 150, width: 0, height: 0 }}>
        <Pressable testID="geo-zero-child" onPress={() => hit('zeroChild')} style={[box('#fc6'), { width: 60, height: 30 }]}>
          <Text>zero</Text>
        </Pressable>
      </View>
      {/* negative margin: neg-b is pulled 30 left over neg-a (60 wide), and drawn on top */}
      <View testID="geo-neg-row" style={{ position: 'absolute', left: 40, top: 220, flexDirection: 'row' }}>
        <Pressable testID="geo-neg-a" onPress={() => hit('negA')} style={[box('#ccc'), { width: 60, height: 40 }]}>
          <Text>A</Text>
        </Pressable>
        <Pressable testID="geo-neg-b" onPress={() => hit('negB')} style={[box('#c9c'), { width: 60, height: 40, marginLeft: -30 }]}>
          <Text>B</Text>
        </Pressable>
      </View>
      {/* a button under an invisible (opacity 0) pressable that takes every touch over it */}
      <Pressable testID="geo-under" onPress={() => hit('under')} style={[box('#6cf'), { position: 'absolute', left: 200, top: 220, width: 100, height: 40 }]}>
        <Text>under</Text>
      </Pressable>
      <Pressable
        testID="geo-ghost"
        onPress={() => hit('ghost')}
        style={{ position: 'absolute', left: 190, top: 210, width: 120, height: 60, opacity: 0, backgroundColor: '#000' }}
      />
      {/* moved off screen by a transform only; its layout box is on screen */}
      <Pressable testID="geo-away" onPress={() => hit('away')} style={[box('#f6c'), { position: 'absolute', left: 40, top: 290, width: 80, height: 40, transform: [{ translateX: 2000 }] }]}>
        <Text>away</Text>
      </Pressable>
      {/* scaled to nothing */}
      <Pressable testID="geo-scale0" onPress={() => hit('scale0')} style={[box('#6fc'), { position: 'absolute', left: 200, top: 290, width: 80, height: 40, transform: [{ scale: 0 }] }]}>
        <Text>s0</Text>
      </Pressable>
      {/* a transform moves it onto the screen from a layout box that is off screen (left -500) */}
      <Pressable testID="geo-back" onPress={() => hit('back')} style={[box('#fa0'), { position: 'absolute', left: -500, top: 360, width: 80, height: 40, transform: [{ translateX: 540 }] }]}>
        <Text>back</Text>
      </Pressable>
      {/* rotateY 90deg: edge-on, invisible, but its box is still there */}
      <Pressable
        testID="geo-edge"
        onPress={() => hit('edge')}
        style={[box('#0af'), { position: 'absolute', left: 200, top: 360, width: 80, height: 40, transform: [{ perspective: 400 }, { rotateY: '90deg' }] }]}
      >
        <Text>edge</Text>
      </Pressable>
      {/* parent clips (overflow hidden) its child, which sits half outside */}
      <View testID="geo-clip" style={{ position: 'absolute', left: 40, top: 430, width: 100, height: 40, overflow: 'hidden', backgroundColor: '#eee' }}>
        <Pressable testID="geo-clipped" onPress={() => hit('clipped')} style={[box('#c66'), { position: 'absolute', left: 70, top: 0, width: 60, height: 40 }]}>
          <Text>clip</Text>
        </Pressable>
      </View>
      {/* nested transforms: a rotated parent with a counter-rotated, scaled child */}
      <View testID="geo-nest" style={{ position: 'absolute', left: 200, top: 430, width: 100, height: 100, backgroundColor: '#ddd', transform: [{ rotate: '90deg' }] }}>
        <Pressable
          testID="geo-nest-child"
          onPress={() => hit('nestChild')}
          style={[box('#393'), { position: 'absolute', left: 0, top: 0, width: 50, height: 20, transform: [{ rotate: '-90deg' }, { scale: 0.5 }] }]}
        >
          <Text style={{ color: '#fff' }}>n</Text>
        </Pressable>
      </View>
    </View>
  );
}
