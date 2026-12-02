import { TextStyle } from 'react-native';

// One neutral page, ink for everything that matters, a single fill for controls and tracks, and
// colour only where money moves: green for gains, red for losses and over-limit.
export const c = {
  bg: '#FFFFFF',
  surface: '#FFFFFF',
  fill: '#F2F2F3',
  ink: '#111113',
  ink2: '#6B6B73',
  ink3: '#A3A3AB',
  line: '#E8E8EB',
  brand: '#111113',
  brandInk: '#FFFFFF',
  pos: '#1F7A4D',
  neg: '#C23B32',
  card: '#1C1C1F',
};

/** Shades of ink for categorical data (splits, allocation), darkest first. */
export const series = ['#111113', '#4A4A52', '#7C7C85', '#ADADB5', '#D6D6DB'];

export const r = { sm: 10, md: 16, lg: 24, pill: 999 };
export const s = { 1: 4, 2: 8, 3: 12, 4: 16, 5: 20, 6: 24 };

// iOS rounds measured text up to the pixel grid, so a float error adds 1/3 pt per line.
// Every text here is single-line; pin its height to the line height.
export const t = {
  display: { fontSize: 40, lineHeight: 48, height: 48, fontWeight: '600' },
  title: { fontSize: 28, lineHeight: 34, height: 34, fontWeight: '700' },
  headline: { fontSize: 17, lineHeight: 22, height: 22, fontWeight: '600' },
  body: { fontSize: 15, lineHeight: 20, height: 20, fontWeight: '400' },
  bodyStrong: { fontSize: 15, lineHeight: 20, height: 20, fontWeight: '600' },
  caption: { fontSize: 13, lineHeight: 18, height: 18, fontWeight: '400' },
  micro: { fontSize: 11, lineHeight: 14, height: 14, fontWeight: '500' },
} satisfies Record<string, TextStyle>;

// Avatars and merchant initials: one neutral treatment, so rows read by name, not by colour.
const neutral = { bg: '#F2F2F3', fg: '#3F3F46' };
export const tone = { c1: neutral, c2: neutral, c3: neutral, c4: neutral, c5: neutral };
export type Tone = keyof typeof tone;

export const tabular: TextStyle = { fontVariant: ['tabular-nums'] };
