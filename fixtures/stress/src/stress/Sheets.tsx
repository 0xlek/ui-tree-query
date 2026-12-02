import { useState } from 'react';
import { Pressable, ScrollView, StyleSheet, Text, TextInput, View } from 'react-native';
import { BottomSheet, BottomSheetProvider, ModalBottomSheet } from '@swmansion/react-native-bottom-sheet';
import { hit } from './hits';

const btn = { paddingHorizontal: 10, paddingVertical: 8, backgroundColor: '#eee' };

// An inline sheet (detents: closed, 200 pt, 60 %) over a tappable list, and a modal sheet sized to its
// content with a scrim. Every press and every settle bumps a counter.
function Inner() {
  const [index, setIndex] = useState(0);
  const [modal, setModal] = useState(0);
  const [text, setText] = useState('');
  return (
    <View testID="sh-root" style={{ flex: 1 }}>
      <View style={{ flexDirection: 'row', gap: 6, padding: 6, flexWrap: 'wrap' }}>
        {[0, 1, 2].map((i) => (
          <Pressable key={i} testID={`sh-open-${i}`} onPress={() => setIndex(i)} style={btn}>
            <Text>index {i}</Text>
          </Pressable>
        ))}
        <Pressable testID="sh-open-modal" onPress={() => setModal(1)} style={btn}>
          <Text>modal</Text>
        </Pressable>
        <Text testID="sh-index">at {index}</Text>
      </View>
      <ScrollView testID="sh-bg">
        {Array.from({ length: 30 }, (_, i) => (
          <Pressable key={i} testID={`sh-bg-row-${i}`} onPress={() => hit(`bg${i}`)} style={{ height: 44, justifyContent: 'center', paddingHorizontal: 16, backgroundColor: i % 2 ? '#f6f6f6' : '#fff' }}>
            <Text>background row {i}</Text>
          </Pressable>
        ))}
      </ScrollView>

      <BottomSheet
        index={index}
        detents={[0, 200, '60%']}
        onIndexChange={(i) => {
          hit(`idx${i}`);
          setIndex(i);
        }}
        onSettle={(i) => hit(`settle${i}`)}
        surface={<View style={[StyleSheet.absoluteFill, { backgroundColor: '#fff' }]} />}
        surfaceStyle={{ borderTopLeftRadius: 16, borderTopRightRadius: 16, boxShadow: '0 -2px 12px rgba(0,0,0,0.2)' }}
      >
        <View testID="sh-content" style={{ padding: 12, gap: 8 }}>
          <Text testID="sh-title" style={{ fontSize: 17, fontWeight: '600' }}>
            Inline sheet
          </Text>
          <View style={{ flexDirection: 'row', gap: 8 }}>
            <Pressable testID="sh-btn-a" onPress={() => hit('a')} style={btn}>
              <Text>A</Text>
            </Pressable>
            <Pressable testID="sh-btn-b" onPress={() => hit('b')} style={btn}>
              <Text>B</Text>
            </Pressable>
          </View>
          <TextInput testID="sh-input" value={text} onChangeText={setText} placeholder="in the sheet" style={{ borderWidth: 1, borderColor: '#999', padding: 8 }} />
          <Text testID="sh-input-val">{JSON.stringify(text)}</Text>
          <ScrollView testID="sh-scroll" style={{ height: 200 }}>
            {Array.from({ length: 20 }, (_, i) => (
              <Pressable key={i} testID={`sh-row-${i}`} onPress={() => hit(`sheetRow${i}`)} style={{ height: 40, justifyContent: 'center' }}>
                <Text>sheet row {i}</Text>
              </Pressable>
            ))}
          </ScrollView>
        </View>
      </BottomSheet>

      <ModalBottomSheet
        index={modal}
        detents={[0, 'content']}
        onIndexChange={(i) => {
          hit(`modalIdx${i}`);
          setModal(i);
        }}
        surface={<View style={[StyleSheet.absoluteFill, { backgroundColor: '#fff' }]} />}
        surfaceStyle={{ borderTopLeftRadius: 16, borderTopRightRadius: 16 }}
      >
        <View testID="sm-content" style={{ padding: 16, gap: 10 }}>
          <Text testID="sm-title" style={{ fontSize: 17, fontWeight: '600' }}>
            Modal sheet
          </Text>
          <Pressable testID="sm-ok" onPress={() => hit('mOk')} style={btn}>
            <Text>ok</Text>
          </Pressable>
          <Pressable
            testID="sm-close"
            onPress={() => {
              hit('mClose');
              setModal(0);
            }}
            style={btn}
          >
            <Text>close</Text>
          </Pressable>
        </View>
      </ModalBottomSheet>
    </View>
  );
}

export function Sheets() {
  return (
    <BottomSheetProvider>
      <Inner />
    </BottomSheetProvider>
  );
}
