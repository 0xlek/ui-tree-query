import { useState } from 'react';
import { ScrollView, Text, TextInput } from 'react-native';
import { hit } from './hits';

const field = { borderWidth: 1, borderColor: '#999', padding: 8, fontSize: 16 };

// Every field echoes its exact value (JSON, with its length in UTF-16 units) into a Text beside it.
function Echo({ id, ...props }: { id: string } & React.ComponentProps<typeof TextInput>) {
  const [v, setV] = useState('');
  return (
    <>
      <TextInput
        testID={id}
        {...props}
        onChangeText={(t) => {
          hit(`${id}Change`);
          setV(t);
        }}
        onSubmitEditing={() => hit(`${id}Submit`)}
        style={[field, props.multiline ? { height: 70 } : null]}
      />
      <Text testID={`${id}-val`} style={{ fontSize: 11 }}>
        {JSON.stringify(v)} len {v.length}
      </Text>
    </>
  );
}

export function Typing() {
  return (
    <ScrollView testID="ty-scroll" keyboardShouldPersistTaps="handled" contentContainerStyle={{ padding: 12, gap: 6 }}>
      <Echo id="ty-max" maxLength={5} placeholder="maxLength 5" />
      <Echo id="ty-emoji" placeholder="emoji" />
      <Echo id="ty-cap" autoCapitalize="characters" autoCorrect={false} placeholder="caps" />
      <Echo id="ty-multi" multiline placeholder="multiline" />
      <Echo id="ty-num" keyboardType="number-pad" placeholder="number pad" />
    </ScrollView>
  );
}
