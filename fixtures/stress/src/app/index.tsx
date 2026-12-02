import { Link } from 'expo-router';
import { useState } from 'react';
import { Pressable, ScrollView, StyleSheet, Text } from 'react-native';
import { SafeAreaView } from 'react-native-safe-area-context';
import { AddMoneySheet } from '@/AddMoneySheet';

const MODES = ['geo', 'text', 'list', 'overlay', 'anim', 'storm', 'keys', 'gest', 'vis', 'memo', 'lay', 'scr', 'z', 'ty', 'tf', 'stk', 'cx', 'sheet', 'ax', 'dm'];

// The fixture's home: a link per stress mode (uitqstress://stress?m=<mode>) and the Add money sheet.
export default function Home() {
  const [open, setOpen] = useState(false);
  return (
    <SafeAreaView style={{ flex: 1 }}>
      <ScrollView testID="home-scroll" contentContainerStyle={styles.list}>
        <Text style={styles.title}>uitq stress fixture</Text>
        <Pressable testID="action-topup" accessibilityRole="button" onPress={() => setOpen(true)} style={styles.row}>
          <Text>Add money</Text>
        </Pressable>
        {MODES.map((m) => (
          <Link key={m} href={{ pathname: '/stress', params: { m } }} asChild>
            <Pressable testID={`mode-${m}`} accessibilityRole="link" style={styles.row}>
              <Text>{m}</Text>
            </Pressable>
          </Link>
        ))}
      </ScrollView>
      <AddMoneySheet open={open} onClose={() => setOpen(false)} />
    </SafeAreaView>
  );
}

const styles = StyleSheet.create({
  list: { padding: 16, gap: 8 },
  title: { fontSize: 22, fontWeight: '600', marginBottom: 8 },
  row: { padding: 12, borderRadius: 8, backgroundColor: '#eef' },
});
