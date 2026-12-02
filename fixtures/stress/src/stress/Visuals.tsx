import { ScrollView, Text, View } from 'react-native';
import Svg, { Circle, G, Path, Rect, Text as SvgText } from 'react-native-svg';

// Known numbers for SVG geometry, shadows, blur and stacked opacity.
export function Visuals() {
  return (
    <ScrollView testID="vs-scroll" contentContainerStyle={{ padding: 16, gap: 20 }}>
      {/* viewBox 100x50 drawn at 200x100: everything is scaled by 2 */}
      <View testID="vs-svg-box" style={{ width: 200, height: 100, backgroundColor: '#f4f4f4' }}>
        <Svg testID="vs-svg" width={200} height={100} viewBox="0 0 100 50">
          {/* fill box 10..40 x 15..35 -> 20..80 x 30..70; stroke 4 adds 2 each side -> 16..84 x 26..74 */}
          <Rect testID="vs-rect" x={10} y={15} width={30} height={20} fill="#ff0000" stroke="#0000ff" strokeWidth={4} />
          {/* centre (70,25) r 15, stroke 2 -> 54..86 x 9..41 in viewBox -> 108..172 x 18..82 */}
          <Circle testID="vs-circle" cx={70} cy={25} r={15} fill="none" stroke="#00aa00" strokeWidth={2} />
          {/* a 10x10 square at (45,20) rotated 45 about its centre (50,25): 42.93..57.07 -> 85.9..114.1 */}
          <G transform="rotate(45 50 25)">
            <Path testID="vs-diamond" d="M45 20 H55 V30 H45 Z" fill="#aa00aa" />
          </G>
          <SvgText testID="vs-svgtext" x={50} y={48} fontSize={6} textAnchor="middle" fill="#333">
            svg text
          </SvgText>
        </Svg>
      </View>
      {/* shadows: iOS shadow props, CSS boxShadow, Android elevation */}
      <View style={{ flexDirection: 'row', gap: 20 }}>
        <View
          testID="vs-shadow"
          style={{ width: 80, height: 60, backgroundColor: '#fff', shadowColor: '#000', shadowOffset: { width: 4, height: 6 }, shadowOpacity: 0.5, shadowRadius: 8 }}
        />
        <View testID="vs-boxshadow" style={{ width: 80, height: 60, backgroundColor: '#fff', boxShadow: '0 4px 10px 2px rgba(255,0,0,0.6)' }} />
        <View testID="vs-elev" style={{ width: 80, height: 60, backgroundColor: '#fff', elevation: 8 }} />
      </View>
      {/* blur filter and stacked opacity: the child is drawn at 0.5 * 0.4 = 0.2 */}
      <View style={{ flexDirection: 'row', gap: 20 }}>
        <View testID="vs-blur" style={{ width: 80, height: 60, backgroundColor: '#36c', filter: [{ blur: 6 }] }} />
        <View testID="vs-op-parent" style={{ opacity: 0.5, width: 80, height: 60, backgroundColor: '#ccc' }}>
          <View testID="vs-op-child" style={{ opacity: 0.4, margin: 10, flex: 1, backgroundColor: '#c00' }} />
        </View>
        <Text testID="vs-hidden-text" style={{ color: 'rgba(0,0,0,0)', fontSize: 16 }}>
          invisible ink
        </Text>
      </View>
      {/* overflow hidden with a border radius: the corner of the child is cut off */}
      <View testID="vs-round" style={{ width: 100, height: 100, borderRadius: 50, overflow: 'hidden', backgroundColor: '#eee' }}>
        <View testID="vs-corner" style={{ position: 'absolute', left: 0, top: 0, width: 20, height: 20, backgroundColor: '#f60' }} />
      </View>
    </ScrollView>
  );
}
