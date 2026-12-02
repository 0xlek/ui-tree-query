import { useState } from 'react';
import { KeyboardAvoidingView, Platform, ScrollView, Text, TextInput, View } from 'react-native';
import { hit } from './hits';

const field = { borderWidth: 1, borderColor: '#999', padding: 8, fontSize: 16, backgroundColor: '#fff' };

export function Keys() {
  const [v, setV] = useState('');
  const [masked, setMasked] = useState('');
  return (
    <View style={{ flex: 1 }}>
      <TextInput testID="ky-top" placeholder="top" style={[field, { margin: 8 }]} onSubmitEditing={() => hit('topSubmit')} />
      <ScrollView testID="ky-scroll" keyboardShouldPersistTaps="handled" contentContainerStyle={{ padding: 8, gap: 8 }}>
        <TextInput testID="ky-multi" multiline placeholder="multi" style={[field, { height: 80 }]} />
        {/* a field whose value the app rewrites on every change (uppercase, max 6) */}
        <TextInput
          testID="ky-masked"
          value={masked}
          onChangeText={(t) => setMasked(t.toUpperCase().replace(/[^A-Z0-9]/g, '').slice(0, 6))}
          placeholder="masked"
          style={field}
        />
        <TextInput testID="ky-secure" secureTextEntry placeholder="secret" style={field} />
        <TextInput testID="ky-ro" editable={false} value="read only" style={field} />
        <View style={{ height: 300 }} />
      </ScrollView>
      {/* pinned at the bottom, not avoiding the keyboard: the keyboard covers it */}
      <TextInput testID="ky-bottom" value={v} onChangeText={setV} placeholder="bottom" style={[field, { margin: 8 }]} />
      <KeyboardAvoidingView behavior={Platform.OS === 'ios' ? 'padding' : undefined}>
        <TextInput testID="ky-avoid" placeholder="avoid" style={[field, { margin: 8 }]} />
      </KeyboardAvoidingView>
    </View>
  );
}
