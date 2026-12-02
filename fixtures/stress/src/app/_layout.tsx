import { Stack } from 'expo-router';
import { StatusBar } from 'expo-status-bar';
import { GestureHandlerRootView } from 'react-native-gesture-handler';
import { BottomSheetProvider } from '@swmansion/react-native-bottom-sheet';
import { LogBox } from 'react-native';

// Warning toasts cover the bottom rows and take touches (uitq refuses taps under them, rightly), so the
// routine suite runs without them; fatal errors still show. EXPO_PUBLIC_LOGBOX=1 brings them back for
// the LogBox cases (see EXPECTED.md).
if (process.env.EXPO_PUBLIC_LOGBOX !== '1') LogBox.ignoreAllLogs(true);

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
