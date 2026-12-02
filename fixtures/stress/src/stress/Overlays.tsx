import { useState } from 'react';
import { Modal, Pressable, Text, View } from 'react-native';
import { hit } from './hits';

const btn = { padding: 10, backgroundColor: '#eee', margin: 6, alignSelf: 'flex-start' as const };

export function Overlays() {
  const [modal, setModal] = useState(false);
  const [veil, setVeil] = useState(false);
  return (
    <View testID="ov-root" style={{ flex: 1 }}>
      <Pressable testID="ov-open-modal" onPress={() => setModal(true)} style={btn}>
        <Text>open transparent modal</Text>
      </Pressable>
      <Pressable testID="ov-veil" onPress={() => setVeil((v) => !v)} style={btn}>
        <Text>{veil ? 'hide veil' : 'show veil'}</Text>
      </Pressable>
      <Pressable testID="ov-target" onPress={() => hit('target')} style={[btn, { backgroundColor: '#9cf' }]}>
        <Text>target</Text>
      </Pressable>
      <Pressable testID="ov-target2" onPress={() => hit('target2')} style={[btn, { backgroundColor: '#fc9', marginTop: 120 }]}>
        <Text>target2</Text>
      </Pressable>

      {/* a translucent veil over the whole body that lets touches through (pointerEvents none) */}
      {veil && <View testID="ov-veil-view" pointerEvents="none" style={{ position: 'absolute', left: 0, top: 0, right: 0, bottom: 0, backgroundColor: 'rgba(0,0,0,0.4)' }} />}

      {/* a box-none layer: only its own button takes touches; the rest falls through to target2 */}
      <View testID="ov-boxnone" pointerEvents="box-none" style={{ position: 'absolute', left: 0, right: 0, top: 150, height: 200 }}>
        <Pressable testID="ov-floating" onPress={() => hit('floating')} style={{ position: 'absolute', right: 20, top: 10, width: 80, height: 40, backgroundColor: '#c9f' }}>
          <Text>floating</Text>
        </Pressable>
      </View>

      <Modal transparent visible={modal} animationType="fade" onRequestClose={() => setModal(false)}>
        <View testID="md-backdrop" style={{ flex: 1, backgroundColor: 'rgba(0,0,0,0.3)', justifyContent: 'center', alignItems: 'center' }}>
          <View testID="md-card" style={{ width: 240, padding: 16, backgroundColor: '#fff', borderRadius: 12 }}>
            <Text testID="md-title">Modal</Text>
            <Pressable testID="md-ok" onPress={() => hit('mdOk')} style={btn}>
              <Text>ok</Text>
            </Pressable>
            <Pressable
              testID="md-close"
              onPress={() => {
                hit('mdClose');
                setModal(false);
              }}
              style={btn}
            >
              <Text>close</Text>
            </Pressable>
          </View>
        </View>
      </Modal>
    </View>
  );
}
