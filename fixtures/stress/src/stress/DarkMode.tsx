import { DynamicColorIOS, Platform, PlatformColor, Text, TextInput, useColorScheme, View } from 'react-native';

// Colours that follow the device appearance, each with a known light and dark value.
export function DarkMode() {
  const scheme = useColorScheme();
  const dark = scheme === 'dark';
  return (
    <View style={{ padding: 12, gap: 10 }}>
      <Text testID="dm-scheme">scheme {String(scheme)}</Text>
      {/* JS-chosen: #FFFFFF in light, #000000 in dark; text the opposite */}
      <View testID="dm-js" style={{ height: 40, backgroundColor: dark ? '#000000' : '#FFFFFF', borderWidth: 1, borderColor: '#888' }}>
        <Text testID="dm-js-text" style={{ color: dark ? '#FFFFFF' : '#000000' }}>
          js colours
        </Text>
      </View>
      {/* native dynamic colours: resolved by the platform, not by React */}
      <View
        testID="dm-native"
        style={{
          height: 40,
          backgroundColor: Platform.OS === 'ios' ? DynamicColorIOS({ light: '#FF0000', dark: '#00FF00' }) : PlatformColor('?android:attr/colorBackground'),
        }}
      >
        <Text testID="dm-native-text" style={{ color: Platform.OS === 'ios' ? PlatformColor('label') : PlatformColor('?android:attr/textColorPrimary') }}>
          platform colours
        </Text>
      </View>
      {/* text on an opaque white box: same colour (invisible), 5/255 off (invisible), 15/255 off (faint but not "same") */}
      <View testID="dm-same-box" style={{ backgroundColor: '#FFFFFF', padding: 6, gap: 4 }}>
        <Text testID="dm-same" style={{ color: '#FFFFFF' }}>white on white</Text>
        <Text testID="dm-near" style={{ color: '#FAFAFA' }}>5 off white</Text>
        <Text testID="dm-far" style={{ color: '#F0F0F0' }}>15 off white</Text>
      </View>
      {/* a plain TextInput: its default text colour is the platform's */}
      <TextInput testID="dm-input" defaultValue="default input" style={{ borderWidth: 1, borderColor: '#888', padding: 8 }} />
    </View>
  );
}
