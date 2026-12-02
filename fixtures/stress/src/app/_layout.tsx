import { Stack } from 'expo-router';
import { StatusBar } from 'expo-status-bar';
import { GestureHandlerRootView } from 'react-native-gesture-handler';
import { BottomSheetProvider } from '@swmansion/react-native-bottom-sheet';

export default function RootLayout() {
  return (
    <GestureHandlerRootView style={{ flex: 1 }}>
      <BottomSheetProvider>
        <Stack screenOptions={{ headerShown: false }} />
        <StatusBar style="dark" />
      </BottomSheetProvider>
    </GestureHandlerRootView>
  );
}
