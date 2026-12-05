#!/usr/bin/env node
'use strict';

const fs = require('fs');
const path = require('path');
const { parseArgs } = require('util');
const gestures = require('../src/gestures');
const { spawn } = require('child_process');
const { createServer } = require('../src/server');
const { query: rawQuery, api } = require('../src/client');
const { incomplete, WALK } = require('../src/complete');
const alignFmt = require('../src/align');
const { chooseCopy, reachAdvice, textRun } = require('../src/target');
const { dragLines } = require('../src/drags');
const afterDiff = require('../src/after');
const settleNav = require('../src/settle');

// Commands answered from the React walk: an answer built from a failed or partial walk must never
// read as a pass. Such a reply stops the command (exit 2: "could not judge") before any verdict is
// printed; with --json it is printed, marked "incomplete", and also exits 2.
class Incomplete extends Error {}
/** A command that refuses to act (exit 1); with --json printed as {ok: false, refused: true, ...}. */
function refusal(message, extra = {}) {
  const e = new Error(message);
  e.refused = true;
  e.details = extra;
  return e;
}
const ACTIONS = new Set(['tap', 'press', 'scroll', 'type', 'focus', 'blur', 'swipe', 'pinch', 'gesture', 'nav', 'back', 'open']);
let jsonOutput = false;
let userCommand = null;
// Commands that only read; anything else sent may be the action itself.
const READS = new Set([...WALK, 'route', 'screens', 'screenshot', 'perf', 'trace', 'ping', 'fps', 'frames', 'scrollstate', 'textinputs', 'keyboard', 'startup']);
let actionSent = false;
async function query(args) {
  const res = await rawQuery(args);
  if (!READS.has(args.cmd)) actionSent = true;
  const why = incomplete(args.cmd, res);
  if (why) {
    // A read an action needed first failed before anything was sent: the action was not performed (a
    // read after it, or the action's own timeout, says nothing of the kind).
    const notDone = ACTIONS.has(userCommand) && !actionSent && !/not performed/.test(why) ? `; the ${userCommand} was not performed` : '';
    if (!jsonOutput || args.internal) throw new Incomplete(`${res.device || 'the app'} could not give a complete answer to "${userCommand || args.cmd}": ${why}${notDone}`);
    res.incomplete = why;
    process.exitCode = 2;
  }
  return res;
}
const format = require('../src/format');
const { parseReference, referenceScreen, referenceParents, appFrames, compare, allowNodes, glob } = require('../src/compare');
const { compareStyles, deltaE, flatten: flattenStyle } = require('../src/styles');
const { decodePng, pixelAt } = require('../src/png');
const traceFmt = require('../src/trace');
const perfFmt = require('../src/perf');
const layersFmt = require('../src/layers');
const startupRun = require('../src/startup');
const analyzer = require('../src/analyzer');
const framesFmt = require('../src/frames');
const shotsPlan = require('../src/shots');
const { version } = require('../package.json');

const QUERY_COMMANDS = ['ping', 'tree', 'measure', 'fits', 'squeezed', 'testids', 'styles'];
const FPS_ACTIONS = ['status', 'show', 'hide', 'start', 'stop', 'read', 'list'];

const HELP = `uitq ${version} · ui-tree-query CLI

Usage
  uitq serve                   Start the server and web UI
  uitq devices                 List every app and device the server knows, with state
  uitq devices --prune         Forget all disconnected devices
  uitq forget <id>             Forget one disconnected device
  uitq skills install          Install skills for coding agents (Claude Code, OpenCode, Codex) so they use uitq
                               instead of screenshots: one core skill plus one small skill per tool (layout,
                               align, styles, touch, act, perf, frames, trace, startup, screenshot), each
                               matched by its keywords. [--agent claude,opencode,codex|all] (default all)
                               [--scope user|project] (default user: every project) [--project <dir>]
                               [--force] replaces same-named skills uitq did not write.
                               uitq skills (list) | remove
  uitq <command> [options]     Query an app

Commands
  ping        Check that the app answers
  tree        React host tree with status and fit verdicts
  measure     React vs native rects, visibility and fit, per node
  fits        Fit verdict for every node
  squeezed    Only nodes that do not fit (--wraps also lists text that wraps). --allow 'glob[=verdict]'
              (repeatable, matches testID or text) counts intended issues instead of listing them;
              with --allow, anything left makes the command exit 1
  styles      Declared (React) vs rendered (native) styles per element (--all: also off-screen ones): colors, borders, radii,
              shadows, opacity, blend modes, blur / Liquid Glass effects, SVG fills and strokes, text
              font and color. --diffs shows only properties where the two disagree
  pixel       The color on screen: uitq pixel <x> <y>, or uitq pixel --testID <id> (inside its corner)
  testids     Every test id on screen (React and native), top to bottom; --plain prints one id per line
  tap         Tap an element: uitq tap <testID> [--index n] [--force] [--direct]
              A quick native touch at its middle (hit testing, Pressability and gesture handlers as for
              a person) when a finger there reaches it. Refused when a user could not reach it now (off
              screen, hidden, under the keyboard or another view) unless --force. --force, --direct, or
              a finger that would reach something else (said) call its onPress (or its nearest
              pressable ancestor's) directly instead. \`uitq press\` also reports what reacted.
  scroll      Scroll a ScrollView: uitq scroll <testID> [--to end|start] [--x n] [--y n] [--dx n] [--dy n] [--animated]
              (--x/--y are offsets from the top; --dx/--dy scroll by an amount from where it is, negative = back)
              (onScroll fires on both platforms; Android fires no momentum-end events for it)
  focus       Focus a text field (shows the keyboard): uitq focus <testID>
              --software-keyboard (focus, type; iOS simulator): show the software keyboard even with a
              hardware keyboard connected, so keyboard coverage can be judged (until the app restarts)
  type        Type like a keyboard does: uitq type <testID> "text" [--clear] [--submit]
              (--submit presses return 300 ms after typing, once the app has re-rendered)
              (fires onChangeText / onSubmitEditing; prints the field afterwards and whether
              the keyboard covers it)
  blur        Unfocus a field, or with no testID dismiss the keyboard: uitq blur [testID]
  compare     Compare frames with reference rectangles: uitq compare ref.json [--tolerance 1]
              [--align <testID>] [--check xywh] [--ignore 'glob,glob'] [--ignore-within 'glob']
              [--anchor left|any] [--verbose]; --ignore-within also skips everything inside a match;
              exits 1 when anything is off or missing. ref.json maps testID to [x, y, w, h] (e.g. from
              getBoundingClientRect in an HTML design), optionally with "screen": {"w": 390, "h": 844}
              and "parents": {testID: parent testID} (the design's nesting, used by --ignore-within
              and --anchor any; without it, containment is guessed from the rectangles).
              --anchor any accepts x when the element keeps its left, right, centre or proportional
              position on the screen or inside its smallest containing reference element.
              --styles compares the reference's "styles" (colors as ΔE, borders, radii, text, SVG)
              with what the app renders instead of frames (--color-tolerance 2.3)
  screenshot  Save what is on screen: uitq screenshot -o screen.jpg [--scale 2] [--quality 0.8] [--png]
              Elements: uitq screenshot --testID <id or glob> [--index n] [-o file | -o dir/]
                the screen cropped to each match, as the user sees it (what covers it too), at the
                device's resolution; --pad <pt> adds context around it. Says when it is covered,
                clipped or under the keyboard; exit 2 for a match that is not on screen.
                --alone: its own native view drawn by itself (PNG, transparent around), its exact
                pixels without what covers it; not for an element flattened into its parent.
  route       The current route (React Navigation / expo-router) and every navigator's stack.
  nav         Open a deep link like the system does, then wait until navigation settles:
                uitq nav myapp://budgets [--within 5000]. Prints the route before → after.
  back        Go back like a person: the edge swipe on iOS, the system back on Android; waits until
              navigation settles. Exits 1 when nothing went back or it did not settle in --within.
              tap --settled waits the same way after a tap. A tap during a screen transition waits
              for it to finish first.
  align       Whether elements line up inside a parent, in device pixels: uitq align <parent> [--nodes 'a,b,c*']
              [--axis x|y|both] [--expect left|center|right|top|bottom] [--index n]. Without --nodes: the
              parent's own children on its cross axis, and the gaps between them. Offsets are from the
              parent's content box (inside padding and border); text is measured by its letters (line
              extent, cap height to baseline), not its line box. 1 px from pixel-grid rounding is
              "rounding", not an error. Exits 1 when something is off.
  layers      What is under a point, top first, and where a touch there goes:
                uitq layers <testID> | --at x,y
  covered     Elements that something is drawn over (headers, sheets, toasts, other screens), full-screen
              overlays, and zIndex that does not win (e.g. Android elevation): uitq covered [--testID glob]
              [--min 5] [--allow glob]; exits 1 when anything is hidden. A fully hidden element's status is "covered".
  press       A native touch, like a finger: uitq press <testID> | --at x,y [--hold ms] [--drag x,y [--steps n]]
              [--cancel]. Prints who takes the touch, the pressed styles while held, and what changed after.
              --cancel ends with a cancelled touch (no onPress). Exits 1 when another element took the touch.
              An element under a sheet or scrim is not pressed (the cover would fire) unless --cancel or --force.
              While a trace records, styles are not read (the reads would take the UI thread).
              --taps 2 [--interval 120] taps twice like a finger (a double tap), played natively.
  swipe       A finger moving like a person's, played natively at display rate:
                uitq swipe --from x,y --to x,y | --path "x,y x,y x,y" [--duration 300] [--ease linear|ease-in|ease-out|ease-in-out]
                uitq swipe <testID> --moves "up 50%, down 50%" [--repeat 3] [--duration 300 (each move)]
              uitq swipe --back: the system back gesture (as uitq back). uitq swipe <sheet> --dismiss: grab a
              sheet near its top and fling it down.
              --release fling (default for paths) lifts while moving, so a scroll view keeps going; hold
              (default for --moves) stops --hold-end ms (150) first. --hold-start ms presses before moving.
              Moves are percent of the element's visible size (or of the screen) or pt/dp. Prints how each
              scroll view under the finger moved, and how far it kept going after release.
  pinch       Two fingers: uitq pinch [<testID>] [--at x,y] [--scale 2] [--span pt] [--rotate deg] [--duration 400]
              scale > 1 spreads (zoom in), < 1 pinches. --span (start distance) defaults to at least 180, since
              Android ignores fingers closer than about 27 mm. Prints the element's frame before and after.
  gesture     Any fingers as timed strokes (JSON): uitq gesture '{"strokes":[{"points":[{"t":0,"x":200,"y":600},
              {"t":300,"x":200,"y":200,"ease":"ease-out"}]}]}' | --file path. Up to 10 fingers; overlapping
              strokes are fingers down together; a stroke that ends with "cancel": true is cancelled.
  startup     Cold-launches the app --runs times (default 5, plus one warm-up run not counted) and times
              each launch from the process start: native launch, React Native start, JS bundle start, first
              React render, first mount, main content, and ready (React's last render that created views
              before --quiet ms without one, default 1000; animation frames do not count). A run that ends on
              a fatal error screen fails and is not counted. The
              app records raw timestamps; the analyzer gives median / p90 per milestone and phase, the
              slowest phase, and outlier runs (host load is recorded per run). Saved with --out file.json
              (default under ~/.uitq/startup). iOS: simulators; Android: emulators and USB devices
              (--serial picks an adb device). uitq startup --compare before.json after.json: what moved beyond the runs' spread.
  run         Builds and launches a debug build of an Expo project with uitq inside, without touching the
              project: uitq run ios|android [--target <simulator or device>] [--project <dir>]
              [--metro-port <n>] [--port <server>] [--server-url ws://host:8347] [--label <name>]. It builds
              in a shadow project under ~/.uitq/run/ (links to the project's files; generated package.json,
              app config with the module's config plugin, and Metro config; the module copied in). Metro
              runs on the real project (Fast Refresh follows edits), adding the module's babel plugin. A
              normal expo run or release build has no uitq. iOS simulators and Android emulators / USB
              devices (adb reverse); other devices through expo run.
  check       The intent-free checks in one call, problems only, exit 1 on any: text that does not fit
              (truncated, squeezed, behind the keyboard, invisible), elements hidden under others, a
              transparent overlay taking touches, touchables a tap misses, touchables without an a11y role
              or name or hidden from screen readers. [--testID glob] [--allow glob[=kind]]... [--json]
  touches     Every element with touch handlers and who a touch reaches, pressed where the element itself
              takes it (not a nested button): conflicts such as a card that takes its button's press;
              disabled elements and elements under a sheet are listed, not conflicts; missing a11y role or
              name. --verify presses each one natively and cancels.
  perf        What the app renders and commits while uitq interacts with it, and what to improve:
                uitq perf start [tag]     record React renders (which components, why: mounted, props,
                                          state, context, parent) and Fabric commits / mounts natively
                uitq tap|press|swipe|...  each action is an interaction in the report
                uitq perf stop [session]  stop and print the report (exit 1 with warnings, 2 when
                                          part of the recording is still on the device); works with
                                          the app closed: what it still holds arrives when it connects
                uitq perf dump [session] [--all] [--json]   the report so far (while recording too);
                                          works with the app closed: sessions are stored by the server
                                          (UITQ_HOME/perf), streamed by the app as it records, and
                                          survive app restarts and reloads (recording resumes)
                uitq perf list | rm <session>   stored sessions
                uitq perf mark <label>    start a new interaction by name
                uitq perf nodes [--json]  host elements, native views, why each View is native, wrappers
                                          native for one removable prop, chains of single-child elements
              Findings: state-too-high, wasted-render, unstable-prop, context-fan-out, animation-on-js,
              clone-without-effect, layout-thrash, slow-commit, commits-before-mount, views-recreated; each
              with the numbers it rests on. Interactions: tap, press, swipe, pinch, gesture, nav, back,
              scroll, focus, type, blur.
  trace       Record values over time (animations, worklet styles, gestures, rendered views):
                uitq trace start <tag> [--watch 'sheet,backdrop'] [--props frame,opacity,transform,backgroundColor,radius,shadow|all (default: frame,opacity,transform,backgroundColor)] [--max ms]
                                 [--max ms] [--capacity slots] [--keep first|last] [--no-interpolations]
                uitq trace watch <tag> <testID>...   also sample these views natively on every frame
                uitq trace stop [tag]                stop one recording, or all
                uitq trace dump [tag] [--all] [--raw [--limit n]] [--json]
                                 animations with curve, overshoot, velocity and frame pacing; declared vs
                                 rendered lag; interpolations; findings. Default tag: the latest recording.
                uitq trace check <tag> '<expectation>'...   exits 1 when one fails, e.g.
                                 'sheet.translateY: 600 -> 0 in 200..400ms'  'no-overshoot backdrop.opacity'
                                 'fps sheet.translateY >= 55'  'lag sheet.translateY <= 2 frames'  'no-drops'
                uitq trace list | clear [tag]
              In the app: import { trace } from '@0xlek/ui-tree-query' — trace.start/log/mark/style/watch,
              callable from worklets. Add '@0xlek/ui-tree-query/babel' to babel plugins to record every
              Reanimated interpolate/interpolateColor call with its call site.
  fps         FPS from hardware vsync timestamps:
                uitq fps show | hide         on-screen counter (numbers only)
                uitq fps                     current fps, display refresh rate, recordings
                uitq fps start [--interval ms]   record one sample per interval (default 1000)
                uitq fps stop [--id fps-1]   stop and print the recording (--csv for all samples)
                uitq fps read [--id fps-1]   read a recording; stopped ones are kept for 30 minutes
                uitq fps list
  frames      Per-frame timing (Android: FrameMetrics, the data behind dumpsys gfxinfo; iOS: display link):
                uitq frames start            record every frame until stop (up to 10 minutes)
                uitq frames stop [--id frames-1] [--max-janky <percent>] [-o file] [--csv]
                                             frame time p50/p90/p95/p99/max, janky frames, missed vsyncs,
                                             hitch ms per second, the slowest frames; on Android the stage
                                             janky frames spend most in. --max-janky: exit 1 above it,
                                             2 with no frame to judge. Exit 2 when frames are missing.
                                             -o saves the raw rows and the report (with --csv: the rows).
                uitq frames read [--id frames-1]   the same for a running or stopped recording (kept 30 minutes)
                uitq frames list
              e.g. uitq frames start && uitq swipe --from 200,700 --to 200,200 && uitq frames stop

Options
  -p, --port <n>       Port for apps, web UI and API (default 8347)
      --host <addr>    serve: address to bind (default 127.0.0.1, use 0.0.0.0 for devices on your network)
      --open           serve: open the web UI in a browser
  -d, --device <sel>   App to query: id or id prefix (ios-3fa9c1), bundle id, app name, label,
                       platform or device name. Repeat it (or use commas) to narrow:
                       -d finance-sample -d ios -d "iPhone 17e".
                       Optional when exactly one app is connected
      --all            Include hidden and off-screen nodes
      --testID <id>    Only nodes with this testID
      --type <name>    Only nodes of this host type, e.g. RCTText
      --owner <name>   Only nodes rendered by this component
      --text <text>    Only nodes whose text contains this
      --tag <n>        Only the node with this native tag
      --json           Print the raw response
      --wait <s>       Without a running server, wait this long for an app (default 15)
      --prune          devices: forget all disconnected devices
  -o, --out <file>     screenshot: where to write the image (default screenshot-<device>.<ext>)
      --scale <n>      screenshot: pixels per pt/dp, 0.1 to 4 (default 1; the device scale gives full resolution)
      --quality <n>    screenshot: JPEG quality, 0.1 to 1 (default 0.7)
      --png            screenshot: save a PNG instead of a JPEG
      --settle <ms>    tap, scroll: wait this long for the app to re-render before returning (default 300);
                       focus, type, blur: wait at most this long for the keyboard and the field to stop
                       moving before judging whether the keyboard covers it (default 3000; 0 = don't wait);
                       screenshot: wait this long before capturing (default 0)
  -h, --help           Show this help
  -v, --version        Show the version

Without a running "uitq serve", query commands start a temporary server on the
port and wait for the app to reconnect, which takes about two seconds.
Devices are remembered in ~/.uitq/devices.json (set UITQ_HOME to move it).`;

// "--y -150": a negative number after an option is its value, not another option.
function joinNegativeValues(argv) {
  const out = [];
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i], next = argv[i + 1];
    if (/^--?[A-Za-z][\w-]*$/.test(a) && next !== undefined && /^-\d*\.?\d+(,-?\d*\.?\d+)*$/.test(next)) {
      out.push(`${a}=${next}`);
      i++;
    } else out.push(a);
  }
  return out;
}

async function main() {
  const { values: o, positionals } = parseArgs({
    args: joinNegativeValues(process.argv.slice(2)),
    allowPositionals: true,
    options: {
      port: { type: 'string', short: 'p', default: process.env.UI_TREE_QUERY_PORT || '8347' },
      host: { type: 'string', default: '127.0.0.1' },
      open: { type: 'boolean', default: false },
      device: { type: 'string', short: 'd', multiple: true },
      all: { type: 'boolean', default: false },
      testID: { type: 'string' },
      type: { type: 'string' },
      owner: { type: 'string' },
      text: { type: 'string' },
      tag: { type: 'string' },
      json: { type: 'boolean', default: false },
      wait: { type: 'string', default: '15' },
      prune: { type: 'boolean', default: false },
      out: { type: 'string', short: 'o' },
      runs: { type: 'string' },
      'metro-port': { type: 'string' },
      project: { type: 'string' },
      'server-url': { type: 'string' },
      label: { type: 'string' },
      target: { type: 'string' },
      quiet: { type: 'string' },
      compare: { type: 'boolean', default: false },
      serial: { type: 'string' },
      scale: { type: 'string' },
      quality: { type: 'string' },
      png: { type: 'boolean', default: false },
      plain: { type: 'boolean', default: false },
      csv: { type: 'boolean', default: false },
      'max-janky': { type: 'string' },
      'build-only': { type: 'boolean', default: false },
      abi: { type: 'string' },
      pad: { type: 'string' },
      agent: { type: 'string' },
      scope: { type: 'string' },
      alone: { type: 'boolean', default: false },
      id: { type: 'string' },
      interval: { type: 'string' },
      wraps: { type: 'boolean', default: false },
      index: { type: 'string' },
      to: { type: 'string' },
      x: { type: 'string' },
      y: { type: 'string' },
      animated: { type: 'boolean', default: false },
      settle: { type: 'string', default: '300' },
      clear: { type: 'boolean', default: false },
      'software-keyboard': { type: 'boolean', default: false },
      submit: { type: 'boolean', default: false },
      tolerance: { type: 'string', default: '1' },
      align: { type: 'string' },
      nodes: { type: 'string' },
      within: { type: 'string' },
      settled: { type: 'boolean', default: false },
      back: { type: 'boolean', default: false },
      dismiss: { type: 'boolean', default: false },
      axis: { type: 'string' },
      expect: { type: 'string' },
      check: { type: 'string', default: 'xywh' },
      verbose: { type: 'boolean', default: false },
      ignore: { type: 'string', multiple: true },
      'ignore-within': { type: 'string', multiple: true },
      allow: { type: 'string', multiple: true },
      anchor: { type: 'string', default: 'left' },
      'ref-width': { type: 'string' },
      diffs: { type: 'boolean', default: false },
      styles: { type: 'boolean', default: false },
      'color-tolerance': { type: 'string', default: '2.3' },
      at: { type: 'string' },
      hold: { type: 'string' },
      drag: { type: 'string' },
      steps: { type: 'string' },
      cancel: { type: 'boolean', default: false },
      force: { type: 'boolean', default: false },
      direct: { type: 'boolean', default: false },
      dx: { type: 'string' },
      taps: { type: 'string' },
      interval: { type: 'string' },
      from: { type: 'string' },
      to: { type: 'string' },
      path: { type: 'string' },
      moves: { type: 'string' },
      repeat: { type: 'string' },
      duration: { type: 'string' },
      ease: { type: 'string' },
      release: { type: 'string' },
      'hold-start': { type: 'string' },
      'hold-end': { type: 'string' },
      scale: { type: 'string' },
      span: { type: 'string' },
      rotate: { type: 'string' },
      file: { type: 'string' },
      dy: { type: 'string' },
      verify: { type: 'boolean', default: false },
      min: { type: 'string' },
      watch: { type: 'string', multiple: true },
      props: { type: 'string' },
      max: { type: 'string' },
      capacity: { type: 'string' },
      keep: { type: 'string' },
      'no-interpolations': { type: 'boolean', default: false },
      raw: { type: 'boolean', default: false },
      limit: { type: 'string' },
      help: { type: 'boolean', short: 'h', default: false },
      version: { type: 'boolean', short: 'v', default: false },
    },
  });
  const cmd = positionals[0];
  jsonOutput = !!o.json;
  userCommand = cmd;
  const device = o.device && o.device.length ? o.device.join(',') : undefined;
  if (!/^\d+$/.test(o.port) || Number(o.port) < 1 || Number(o.port) > 65535) throw new Error('--port must be a number from 1 to 65535');
  const port = Number(o.port);
  if (o.version) return console.log(version);
  if (o.help || !cmd) return console.log(HELP);

  if (cmd === 'serve') return serve({ port, host: o.host, open: o.open });

  if (cmd === 'run') {
    const platform = positionals[1];
    if (platform !== 'ios' && platform !== 'android') throw new Error('Usage: uitq run ios|android [--target <simulator or device>] [--project <dir>] [--metro-port <n>] [--server-url ws://host:8347] [--label <name>] [-- <expo run args>]');
    const runner = require('../src/run');
    const project = runner.findProject(o.project || process.cwd());
    // iOS simulators reach the Mac's localhost; Android gets the server through adb reverse on its own.
    const serverUrl = o['server-url'];
    const serverPort = serverUrl && /:(\d+)/.test(serverUrl.replace(/^ws:\/\//, '')) ? Number(/:(\d+)/.exec(serverUrl.replace(/^ws:\/\//, ''))[1]) : port;
    const shadow = runner.prepare(project, { iosUrl: serverUrl || `ws://localhost:${serverPort}`, androidUrl: `ws://localhost:${serverPort}`, label: o.label });
    console.error(format.c.dim(`uitq run: ${project} → building in ${shadow} (nothing is written to the project)`));
    process.exitCode = await runner.launch(shadow, platform, {
      project,
      target: o.target, metroPort: o['metro-port'] ? wholeNumber(o['metro-port'], '--metro-port') : undefined, serverPort, extra: positionals.slice(2),
      buildOnly: o['build-only'], abi: o.abi,
    });
    return;
  }

  if (cmd === 'skills') {
    // Skills for coding agents (Claude Code, OpenCode, Codex): they query the app through uitq
    // instead of taking screenshots.
    const skills = require('../src/skills');
    const action = positionals[1] || 'list';
    if (!['install', 'remove', 'list'].includes(action)) throw new Error('Usage: uitq skills install|remove|list [--agent claude,opencode,codex|all] [--scope user|project] [--project <dir>] [--force]');
    // --project <dir> means the project scope; the directory must exist (a typo is not created).
    const scope = o.scope || (o.project ? 'project' : 'user');
    if (!['user', 'project'].includes(scope)) throw new Error('--scope must be user (every project) or project');
    if (o.project && scope !== 'project') throw new Error('--project is for --scope project');
    const agents = skills.parseAgents(o.agent);
    const projectDir = path.resolve(o.project || process.cwd());
    if (scope === 'project' && !(fs.existsSync(projectDir) && fs.statSync(projectDir).isDirectory())) throw new Error(`${projectDir} is not a directory`);
    const c = format.c;
    if (action === 'list') {
      const res = skills.list({ agents, scope, projectDir });
      if (o.json) return console.log(JSON.stringify({ available: skills.available(), agents: res }, null, 2));
      if (res.some((r) => r.error)) process.exitCode = 1;
      return console.log(res.map((r) => `${skills.NAMES[r.agent]}  ${c.dim(r.dir)}\n  ${r.error ? c.red(`cannot read: ${r.error}`) : r.installed.length ? r.installed.map((i) => `${i.name}${i.version ? c.dim(` ${i.version}`) : ''}`).join(', ') : c.dim('none installed')}`).join('\n'));
    }
    if (action === 'remove') {
      const res = skills.remove({ agents, scope, projectDir });
      if (o.json) return console.log(JSON.stringify(res, null, 2));
      if (res.some((r) => r.error)) process.exitCode = 1;
      return console.log(res.map((r) => `${skills.NAMES[r.agent]}  ${c.dim(r.dir)}  ${r.error ? c.red(`cannot remove: ${r.error}`) : `removed ${r.removed.length ? r.removed.join(', ') : 'nothing'}`}`).join('\n'));
    }
    const res = skills.install({ agents, scope, projectDir, force: o.force, version });
    if (o.json) console.log(JSON.stringify(res, null, 2));
    else {
      for (const r of res) {
        console.log(`${c.bold(skills.NAMES[r.agent])}  ${c.dim(r.dir)}\n  ${r.installed.length} skills: ${r.installed.join(', ')}`);
        if (r.removed.length) console.log(c.dim(`  removed old: ${r.removed.join(', ')}`));
        if (r.skipped.length) console.log(c.yellow(`  not replaced (a skill of that name not installed by uitq): ${r.skipped.join(', ')}; --force replaces them`));
        if (r.error) console.log(c.red(`  not installed: ${r.error}`));
      }
      console.log(c.dim('Agents pick them up in a new session. uitq skills remove takes them out.'));
    }
    if (res.some((r) => r.skipped.length || r.error)) process.exitCode = 1;
    return;
  }

  if (cmd === 'devices') {
    if (o.prune) {
      const { removed } = await api({ port, method: 'DELETE', path: '/api/devices' });
      return console.log(`Forgot ${removed} disconnected device${removed === 1 ? '' : 's'}.`);
    }
    const list = await api({ port, path: '/api/devices' });
    return console.log(o.json ? JSON.stringify(list, null, 2) : format.devices(list));
  }

  if (cmd === 'forget') {
    if (!positionals[1]) throw new Error('Usage: uitq forget <id>');
    await api({ port, method: 'DELETE', path: `/api/devices/${encodeURIComponent(positionals[1])}` });
    return console.log(`Forgot ${positionals[1]}.`);
  }

  if (!/^\d+$/.test(o.wait)) throw new Error('--wait must be a whole number of seconds');

  if (cmd === 'screenshot' && o.testID) {
    // One picture per matching element: the screen cropped to it (as the user sees it), or with
    // --alone its own view drawn by itself (its exact pixels, transparent around).
    const params = {};
    for (const k of ['scale', 'quality']) {
      if (o[k] === undefined) continue;
      if (!/^\d*\.?\d+$/.test(o[k])) throw new Error(`--${k} must be a number`);
      params[k] = Number(o[k]);
    }
    // PNG by default (every pixel as drawn). JPEG when -o names a .jpg file, or --quality asks for it.
    const oneFile = shotsPlan.namesFile(o.out);
    const ext = oneFile ? path.extname(o.out).toLowerCase() : '';
    if (oneFile && !['.png', '.jpg', '.jpeg'].includes(ext)) throw new Error('-o names a .png or .jpg file, or a directory (dir/)');
    if (o.quality !== undefined && (o.alone || o.png)) throw new Error(`--quality is for JPEG: ${o.alone ? '--alone draws a PNG (transparent around the view)' : '--png asks for a PNG'}`);
    const jpeg = ext === '.jpg' || ext === '.jpeg' || (!oneFile && o.quality !== undefined);
    if (jpeg && (o.alone || o.png)) throw new Error(o.alone ? '--alone draws a PNG (transparent around the view): name the file .png' : '--png and a .jpg file do not combine');
    if (!jpeg && o.quality !== undefined) throw new Error('--quality is for JPEG: name the file .jpg (or leave out --quality)');
    params.format = jpeg ? 'jpeg' : 'png';
    const pad = o.pad !== undefined ? Number(o.pad) : 0;
    if (!(pad >= 0 && pad <= 500)) throw new Error('--pad must be a number of pt/dp from 0 to 500');
    if (o.alone && o.pad !== undefined) throw new Error('--pad is for the seen picture: --alone draws the view by itself, at its own size');
    const index = o.index !== undefined ? wholeNumber(o.index, '--index') : undefined;
    if (process.argv.some((a) => a === '--settle' || a.startsWith('--settle='))) {
      await new Promise((r) => setTimeout(r, Math.min(wholeNumber(o.settle, '--settle'), 10000)));
    }
    const waitMs = Number(o.wait) * 1000;
    const m = await query({ port, device, cmd: 'measure', params: { visibleOnly: false, match: { testID: o.testID } }, waitMs });
    const nodes = (m.result && m.result.joined) || [];
    const kb = m.result && m.result.keyboard && m.result.keyboard.h > 0 ? m.result.keyboard : undefined;
    const shots = shotsPlan.plan(nodes, { alone: o.alone, pad, index, keyboard: kb });
    if (!shots.length) throw Object.assign(new Error(`No element with testID "${o.testID}"${index !== undefined ? ` at index ${index}` : ''} on this screen`), { notJudged: true });
    if (oneFile && shots.filter((x) => !x.skip).length > 1) throw new Error(`${shots.filter((x) => !x.skip).length} elements match "${o.testID}": -o names one file. Give a directory (-o ${path.basename(o.out, path.extname(o.out))}/) or --index`);
    const results = [];
    for (const s of shots) {
      if (s.skip) {
        results.push({ name: s.name, testID: s.node.testID, tag: s.node.tag, status: s.node.status, skipped: s.skip, note: null });
        continue;
      }
      const res = await query({ port, device, cmd: 'screenshot', params: { ...params, ...s.params }, waitMs });
      const shot = res.result && res.result.screenshot;
      if (!shot || !shot.image) {
        results.push({ name: s.name, testID: s.node.testID, tag: s.node.tag, status: s.node.status, skipped: (shot && shot.error) || 'the app returned no image', note: null });
        continue;
      }
      const file = shotsPlan.fileFor(o.out, s.name, shot.format === 'png' ? 'png' : 'jpg', oneFile);
      fs.mkdirSync(path.dirname(file), { recursive: true });
      fs.writeFileSync(file, Buffer.from(shot.image, 'base64'));
      results.push({ name: s.name, testID: s.node.testID, tag: s.node.tag, status: s.node.status, file, mode: o.alone ? 'alone' : 'seen',
        pixelWidth: shot.pixelWidth, pixelHeight: shot.pixelHeight, scale: shot.scale, rect: shot.rect || { w: shot.w, h: shot.h }, note: s.note || null });
    }
    // Exit 2 when an element could not be pictured (not on screen, no view of its own).
    if (results.some((r) => r.skipped)) process.exitCode = 2;
    if (o.json) return console.log(JSON.stringify({ device: m.device, app: m.app, ok: results.some((r) => !r.skipped), shots: results }, null, 2));
    const c = format.c;
    const lines = results.map((r) => {
      const who = `${c.cyan(r.testID || r.name)}${shots.length > 1 ? c.dim(` #${r.tag}`) : ''}`;
      if (r.skipped) return `${who}  ${c.yellow(`no picture: ${r.skipped}`)}`;
      const n1 = (v) => Math.round(v * 10) / 10;
      const where = r.rect && Number.isFinite(r.rect.x) ? ` at ${n1(r.rect.x)},${n1(r.rect.y)}` : '';
      return `${who}  ${r.file}  ${r.pixelWidth}×${r.pixelHeight}px · ${n1(r.rect.w)}×${n1(r.rect.h)}${where} at ${r.scale}x · ${r.mode}${r.note ? `\n  ${c.yellow(r.note)}` : ''}`;
    });
    return console.log(`${c.dim(`${m.device} · ${m.app || ''}`)}\n${lines.join('\n')}`);
  }

  if (cmd === 'screenshot') {
    const params = {};
    for (const k of ['scale', 'quality']) {
      if (o[k] === undefined) continue;
      if (!/^\d*\.?\d+$/.test(o[k])) throw new Error(`--${k} must be a number`);
      params[k] = Number(o[k]);
    }
    if (o.png) params.format = 'png';
    // --settle defaults to 300 for tap/scroll; for screenshot only an explicit value waits.
    if (process.argv.some((a) => a === '--settle' || a.startsWith('--settle='))) {
      await new Promise((r) => setTimeout(r, Math.min(wholeNumber(o.settle, '--settle'), 10000)));
    }
    const res = await query({ port, device, cmd, params, waitMs: Number(o.wait) * 1000 });
    if (o.json) return console.log(JSON.stringify(res, null, 2));
    const shot = res && res.result && res.result.screenshot;
    if (res.ok === false || !shot || typeof shot.image !== 'string' || !shot.image) {
      throw new Error((shot && shot.error) || res.error || 'The app returned no image');
    }
    const ext = shot.format === 'png' ? 'png' : 'jpg';
    const file = path.resolve(o.out || `screenshot-${String(res.device).replace(/[^a-z0-9-]/gi, '')}.${ext}`);
    fs.writeFileSync(file, Buffer.from(shot.image, 'base64'));
    return console.log(`${file}  ${shot.pixelWidth}×${shot.pixelHeight}px · screen ${shot.w}×${shot.h} at ${shot.scale}x · ${res.device}`);
  }

  if (cmd === 'fps') {
    const action = positionals[1] || 'status';
    if (!FPS_ACTIONS.includes(action)) throw new Error(`Unknown fps action "${action}". Use one of: ${FPS_ACTIONS.join(', ')}`);
    const params = { action };
    if (o.id) params.id = o.id;
    if (o.interval !== undefined) {
      if (!/^\d+$/.test(o.interval)) throw new Error('--interval must be a whole number of milliseconds');
      params.interval = Number(o.interval);
    }
    const res = await query({ port, device, cmd, params, waitMs: Number(o.wait) * 1000 });
    if (o.json) return console.log(JSON.stringify(res, null, 2));
    const out = format.fps(res, { csv: o.csv });
    if (res.result && res.result.error) throw new Error(res.result.error);
    return console.log(out);
  }

  if (cmd === 'frames') {
    const action = positionals[1] || 'list';
    const ACTIONS = ['start', 'stop', 'read', 'list', 'status'];
    if (!ACTIONS.includes(action)) throw new Error(`Unknown frames action "${action}". Use one of: ${ACTIONS.join(', ')}`);
    let maxJanky;
    if (o['max-janky'] !== undefined) {
      if (!/^\d+(\.\d+)?$/.test(o['max-janky']) || Number(o['max-janky']) > 100) throw new Error('--max-janky must be a percentage from 0 to 100');
      maxJanky = Number(o['max-janky']);
    }
    if (o.csv && (o.json || maxJanky !== undefined)) throw new Error('--csv prints the raw rows only: it does not combine with --json or --max-janky');
    const params = { action };
    if (o.id) params.id = o.id;
    const res = await query({ port, device, cmd, params, waitMs: Number(o.wait) * 1000 });
    const result = res.result || {};
    if (result.error) {
      const e = new Error(result.error);
      e.notJudged = /no running|no such|needs Android/.test(result.error);
      throw e;
    }
    if (action === 'start') {
      if (o.json) return console.log(JSON.stringify(res, null, 2));
      const others = Array.isArray(result.alsoRunning) && result.alsoRunning.length ? `\n${format.c.yellow(`Also recording: ${result.alsoRunning.join(', ')} (stop each with uitq frames stop --id <id>)`)}` : '';
      return console.log(`${res.device} · ${framesFmt.recordingLine(result.recording || {}, format.c)}${others}\nStop it with: uitq frames stop${result.alsoRunning && result.alsoRunning.length ? ` --id ${result.recording && result.recording.id}` : ''}`);
    }
    if (action === 'list' || action === 'status') return console.log(o.json ? JSON.stringify(res, null, 2) : framesFmt.list(res, format.c));
    const rec = result.recording || {};
    // Window counts are the current recording's: they belong to a stop, or to a read of a running one.
    const current = action === 'stop' || rec.status === 'recording';
    const windows = current ? { windows: result.windows, windowsUnreachable: result.windowsUnreachable } : {};
    // Frames missing: the cap, unreported ones, a dialog not reachable, or no window listened to at all (Android).
    const missing = !!(rec.truncated || rec.lostReports || windows.windowsUnreachable || (res.platform === 'android' && windows.windows === 0));
    if (o.csv) {
      if (missing) process.exitCode = 2;
      if (!o.out) return console.log(framesFmt.csv(rec));
      fs.writeFileSync(path.resolve(o.out), `${framesFmt.csv(rec)}\n`);
      return console.log(format.c.dim(`saved: ${path.resolve(o.out)}`));
    }
    const rep = await analyzer.analyze(`${JSON.stringify(rec)}\n`, { args: ['frames'] });
    if (o.out) fs.writeFileSync(path.resolve(o.out), JSON.stringify({ device: res.device, app: res.app, platform: res.platform, at: new Date().toISOString(), ...windows, report: rep, recording: rec }, null, 2));
    // 1: over --max-janky. 2: nothing to judge, or frames missing (cap reached, unreported, a window not recorded).
    const incomplete = missing;
    // Over the limit fails even with frames missing; under it, missing frames could have been janky: not judged.
    const over = !!rep.frames && (rep.jankyPct || 0) > maxJanky;
    const judged = maxJanky === undefined ? undefined : over ? false : rep.frames && !incomplete ? true : null;
    if (judged === false) process.exitCode = 1;
    else if (judged === null || incomplete) process.exitCode = 2;
    if (o.json) {
      const { frames: _rows, ...meta } = rec;
      return console.log(JSON.stringify({ device: res.device, app: res.app, platform: res.platform, ok: true, ...windows, incomplete, recording: meta, report: rep, ...(maxJanky !== undefined ? { maxJanky, passed: judged } : {}) }, null, 2));
    }
    console.log(framesFmt.report(rep, rec, res.device, format.c, { maxJanky, judged, platform: res.platform, ...windows }));
    if (o.out) console.log(format.c.dim(`saved: ${path.resolve(o.out)}`));
    return;
  }

  if (cmd === 'perf') {
    const action = positionals[1] || 'dump';
    const ACTIONS = ['start', 'stop', 'dump', 'mark', 'status', 'nodes', 'list', 'rm'];
    if (!ACTIONS.includes(action)) throw new Error(`Unknown perf action "${action}". Use one of: ${ACTIONS.join(', ')}`);
    const waitMs = Number(o.wait) * 1000;
    if (action === 'nodes') {
      const res = await query({ port, device, cmd: 'perfnodes', params: { visibleOnly: false }, waitMs });
      if (o.json) return console.log(JSON.stringify(res, null, 2));
      if (res.ok === false || (res.result && res.result.error)) throw new Error(res.error || res.result.error);
      return console.log(perfFmt.nodes(res, format.c, { all: o.all }));
    }
    if (action === 'mark') {
      const st = await query({ port, device, cmd: 'perf', params: { action: 'status' }, waitMs });
      if (!(st.result && st.result.running)) throw refusal(`${st.device || device} · not recording: nothing to mark. Run uitq perf start first.`, { status: 'not-recording' });
    }
    const params = { action };
    if (action === 'start' && positionals[2]) params.tag = positionals[2];
    if ((action === 'dump' || action === 'rm' || action === 'stop') && positionals[2]) params.session = positionals[2];
    if (action === 'rm' && !params.session) throw new Error('Usage: uitq perf rm <session>');
    if (action === 'start' && o.force) params.force = true;
    if (action === 'mark') {
      if (!positionals[2]) throw new Error('Usage: uitq perf mark <label>');
      params.label = positionals.slice(2).join(' ');
    }
    const res = await query({ port, device, cmd: 'perf', params, waitMs });
    const r = res.result || {};
    if (r.ok === false) {
      if (r.running) throw refusal(`${res.device || device} · ${r.error}`, { status: 'recording' });
      throw new Error(r.error || 'perf failed');
    }
    if (action === 'start') {
      if (o.json) return console.log(JSON.stringify(res, null, 2));
      const what = [r.renders ? 'React renders' : format.c.yellow('no React renders (no DevTools hook)'), r.commits ? 'Fabric commits and mounts' : format.c.yellow('no Fabric commits (not the new architecture)')];
      return console.log(`${res.device} · perf recording${params.tag ? ` "${params.tag}"` : ''} · session ${r.session} · ${what.join(', ')}. Interact, then uitq perf stop.`);
    }
    if (action === 'list') {
      if (o.json) return console.log(JSON.stringify(res, null, 2));
      const list = r.sessions || [];
      if (!list.length) return console.log('No perf sessions stored. Start one with: uitq perf start');
      return console.log(list.map((x) => `${x.id}  ${(x.appEnded && x.state !== 'stopped' ? 'app ended' : x.state).padEnd(9)} ${JSON.stringify(x.tag)} · ${x.device || '?'}${x.app ? ` (${x.app})` : ''} · ${x.startedAt}`).join('\n'));
    }
    if (action === 'rm') {
      if (o.json) return console.log(JSON.stringify(res, null, 2));
      return console.log(`removed ${r.removed}`);
    }
    if (action === 'mark' || action === 'status') {
      if (o.json) return console.log(JSON.stringify(res, null, 2));
      return console.log(`${res.device} · ${action === 'mark' ? `marked "${params.label}"` : r.running ? 'recording' : `not recording${r.appEnded && r.session ? ` (session ${r.session} is still open here: the app ended it on its side; uitq perf stop closes it)` : ''}`}`);
    }
    // stop and dump: the report, computed by the server from the session it stored.
    if (action === 'stop' && r.wasRecording === false && !r.session) {
      if (o.json) return console.log(JSON.stringify(res, null, 2));
      throw refusal(`${res.device || device} · not recording: nothing to stop`, { status: 'not-recording' });
    }
    if ((r.findings || []).some((f) => f.severity === 'warning')) process.exitCode = 1;
    if (r.incomplete) process.exitCode = 2;
    if (o.json) return console.log(JSON.stringify(res, null, 2));
    return console.log(perfFmt.report(res, format.c, { all: o.all }));
  }

  if (cmd === 'trace') {
    const action = positionals[1] || 'list';
    const ACTIONS = ['start', 'stop', 'list', 'dump', 'check', 'clear', 'watch'];
    if (!ACTIONS.includes(action)) throw new Error(`Unknown trace action "${action}". Use one of: ${ACTIONS.join(', ')}`);
    const params = { action: action === 'check' ? 'dump' : action };
    const tag = positionals[2];
    if (tag) params.tag = tag;
    const list = (v) => v.flatMap((x) => x.split(',')).map((x) => x.trim()).filter(Boolean);
    const props = o.props ? list([o.props]) : undefined;
    if (action === 'start') {
      if (!tag) throw new Error('Usage: uitq trace start <tag> [--watch <testIDs>] [--props frame,opacity,transform] [--max ms] [--capacity n] [--keep last]');
      if (o.max !== undefined) params.max = wholeNumber(o.max, '--max');
      if (o.capacity !== undefined) params.capacity = wholeNumber(o.capacity, '--capacity');
      if (o.keep !== undefined) params.keep = o.keep;
      if (o['no-interpolations']) params.interpolations = false;
      if (o.watch) params.watch = { ids: list(o.watch), ...(props ? { props } : {}) };
    }
    if (action === 'watch') {
      const ids = list([...positionals.slice(3), ...(o.watch || [])]);
      if (!tag || !ids.length) throw new Error('Usage: uitq trace watch <tag> <testID>... [--props frame,opacity,transform,backgroundColor,radius]');
      params.ids = ids;
      if (props) params.props = props;
    }
    if (action === 'dump' && o.raw) {
      params.raw = true;
      if (o.limit !== undefined) params.limit = wholeNumber(o.limit, '--limit');
    }
    const expectations = action === 'check' ? positionals.slice(3) : [];
    if (action === 'check' && !expectations.length) {
      throw new Error(`Usage: uitq trace check <tag> '<expectation>'...\nExpectations:\n  ${traceFmt.GRAMMAR.join('\n  ')}`);
    }
    const parsed = expectations.map((e) => traceFmt.parseExpectation(e));
    const res = await query({ port, device, cmd, params, waitMs: Number(o.wait) * 1000 });
    const result = res.result || {};
    if (res.ok === false || result.ok === false) throw new Error(result.error || res.error || 'trace failed');
    if (action === 'check') {
      const rows = parsed.map((e) => traceFmt.evaluate(result, e));
      if (o.json) console.log(JSON.stringify(rows, null, 2));
      else for (const r of rows) console.log(`${r.ok ? format.c.green('pass') : format.c.red('FAIL')}  ${r.text}  ${format.c.dim(r.detail)}`);
      if (rows.some((r) => !r.ok)) process.exitCode = 1;
      return;
    }
    if (o.json) return console.log(JSON.stringify(res, null, 2));
    if (action === 'dump' && o.raw) return console.log(traceFmt.events(result, format.c));
    if (action === 'dump') return console.log(traceFmt.summary(result, format.c, { all: o.all }));
    if (action === 'stop') {
      const stopped = result.stopped || [];
      if (!stopped.length) return console.log('No running trace recording' + (tag ? ` "${tag}"` : '') + '.');
      return console.log(traceFmt.list({ recordings: stopped }, format.c) + `\nRead it with: uitq trace dump ${stopped.length === 1 ? stopped[0].tag : '<tag>'}`);
    }
    if (action === 'clear') return console.log(`Cleared ${result.cleared} recording${result.cleared === 1 ? '' : 's'}.`);
    if (action === 'start' || action === 'watch') return console.log(traceFmt.list({ recordings: [result] }, format.c));
    return console.log(traceFmt.list(result, format.c));
  }

  if (cmd === 'startup') {
    const quiet = o.quiet !== undefined ? wholeNumber(o.quiet, '--quiet') : 1000;
    if (o.compare) {
      const [a, b] = positionals.slice(1);
      if (!a || !b) throw new Error('Usage: uitq startup --compare before.json after.json');
      const read = (f) => {
        const j = JSON.parse(fs.readFileSync(f, 'utf8'));
        if (!j || !j.report) throw new Error(`${f} is not a uitq startup result`);
        return j.report;
      };
      const cmp = await analyzer.analyze(`${JSON.stringify(read(a))}\n${JSON.stringify(read(b))}\n`, { args: ['startup-compare'] });
      if (o.json) return console.log(JSON.stringify(cmp, null, 2));
      if (cmp.verdict === 'slower' || cmp.failedAfter) process.exitCode = 1;
      return console.log(startupRun.formatCompare(cmp, a, b, format.c));
    }
    const runs = o.runs !== undefined ? wholeNumber(o.runs, '--runs') : 5;
    if (runs < 1 || runs > 100) throw new Error('--runs must be 1 to 100');
    const ping = await query({ port, device, cmd: 'ping', params: {}, waitMs: Number(o.wait) * 1000 });
    const id = ping.device;
    const recOf = async () => ((await api({ port, path: '/api/devices' })) || []).find((d) => d.id === id);
    const rec = await recOf();
    if (!rec) throw new Error(`device ${id} is not known to the server`);
    const first = await query({ port, device: id, cmd: 'startup', params: {}, waitMs: 5000 });
    const target = await startupRun.launcher(rec, { serial: o.serial, pid: first.result && first.result.pid });
    const os = require('os');
    const out = o.out || path.join(process.env.UITQ_HOME || path.join(os.homedir(), '.uitq'), 'startup', `${id}-${new Date().toISOString().replace(/[:.]/g, '-')}.json`);
    fs.mkdirSync(path.dirname(path.resolve(out)), { recursive: true });
    const rawPath = `${out}.runs.ndjson`;
    fs.writeFileSync(rawPath, '');
    const sleep = (t) => new Promise((r) => setTimeout(r, t));
    const lines = [];
    let session = rec.sessionId;
    for (let k = 0; k <= runs; k++) {
      process.stderr.write(format.c.dim(`run ${k}${k === 0 ? ' (warm-up)' : ''} of ${runs}: relaunching… `));
      const load = os.loadavg()[0];
      await target.kill();
      await sleep(800);
      await target.launch();
      // The relaunched app connects again with a new session.
      let now = null;
      for (const until = Date.now() + 60000; Date.now() < until; await sleep(300)) {
        now = await recOf().catch(() => null);
        if (now && now.state === 'connected' && now.sessionId && now.sessionId !== session) break;
        now = null;
      }
      if (!now) {
        // Not left closed: launched once more, so the app is running for whatever comes next.
        const again = await target.launch().then(() => 'It was launched again', (e) => `Launching it again failed too (${e.message})`);
        throw new Error(`run ${k}: the app did not connect again within 60 s after launching (a slow or loaded simulator/emulator?). ${again}; retry when the machine is less busy.`);
      }
      session = now.sessionId;
      // Raw record: taken once the screen stopped mounting for --quiet ms (or after 30 s).
      let record = null;
      for (const until = Date.now() + 30000; Date.now() < until; await sleep(400)) {
        const r = await query({ port, device: id, cmd: 'startup', params: {}, waitMs: 5000 }).catch(() => null);
        record = r && r.result;
        if (startupRun.settled(record, quiet)) break;
      }
      // A fatal error on screen (LogBox's inspector, the RedBox): the run failed, whatever it measured.
      const failed = startupRun.failure(await query({ port, device: id, cmd: 'testids', params: {}, waitMs: 5000 }).catch(() => null));
      const line = JSON.stringify({ run: k, warmup: k === 0, load: Math.round(load * 100) / 100, ...(failed ? { failed } : {}), record });
      lines.push(line);
      fs.appendFileSync(rawPath, `${line}\n`);
      process.stderr.write(failed ? format.c.red(`failed: ${failed}\n`) : format.c.dim('recorded\n'));
    }
    const report = await analyzer.analyze(`${lines.join('\n')}\n`, { args: ['startup', quiet] });
    const saved = { device: id, app: rec.appName, platform: rec.platform, where: target.where, debug: true, quietMs: quiet, at: new Date().toISOString(), runs: lines.map((l) => JSON.parse(l)), report };
    fs.writeFileSync(out, JSON.stringify(saved, null, 2));
    if (o.json) return console.log(JSON.stringify(saved, null, 2));
    console.log(startupRun.format(saved, format.c));
    return console.log(format.c.dim(`saved: ${out} (raw runs: ${rawPath})`));
  }

  if (cmd === 'check') {
    const waitMs = Number(o.wait) * 1000;
    const match = o.testID ? { match: { testID: o.testID } } : {};
    // An answer the app could not give is not a clean screen: nothing judged (exit 2).
    const answered = (r, c) => {
      if (r && r.ok === false) throw Object.assign(new Error(`${r.device || device || 'the app'} could not answer "${c}": ${r.error || 'unknown error'}`), { notJudged: true });
      return r;
    };
    const sq = answered(await query({ port, device, cmd: 'squeezed', params: { ...match }, waitMs }), 'squeezed');
    const dev = sq.device || device;
    const ask = async (c, params) => answered(await query({ port, device: dev, cmd: c, params, waitMs }), c);
    if (o.testID) {
      // A --testID that matches nothing is not a pass.
      const m = await ask('measure', { visibleOnly: false, ...match });
      const all = (m.result && m.result.joined) || [];
      if (!all.length) throw Object.assign(new Error(`No element with testID "${o.testID}" on this screen: nothing was checked`), { notJudged: true });
      // The checks judge what is on screen: matches that are all scrolled away or hidden are not judged.
      const away = ['offscreen', 'hidden', 'invisible', 'zero-size', 'detached'];
      if (all.every((n) => away.includes(n.status))) {
        throw Object.assign(new Error(`"${o.testID}" matches ${all.length} element${all.length === 1 ? '' : 's'}, none on screen (${[...new Set(all.map((n) => n.status))].join(', ')}): nothing was checked. Scroll it into view first.`), { notJudged: true });
      }
    }
    const cv = await ask('covered', { min: 0.1, ...match });
    const tm = await ask('touchmap', match);
    const found = [];
    const add = (n, kind, text) => found.push({ testID: n.testID, text: typeof n.text === 'string' ? n.text : undefined, type: n.type, verdict: kind, kind, problem: text });
    for (const n of (sq.result && sq.result.nodes) || []) add(n, (n.fit && n.fit.verdict) || n.verdict, ((n.fit && n.fit.issues) || n.issues || []).map(format.issueText).join('; '));
    for (const n of (cv.result && cv.result.nodes) || []) {
      const by = ((n.coverage || {}).by || []).filter((b) => b.opaque && !b.devOverlay);
      if (n.stack || !by.length || !((n.coverage || {}).opaque >= 0.1)) continue;
      add(n, 'covered', `${Math.round(n.coverage.opaque * 100)}% hidden under ${by.map(layersFmt.who).join(', ')}`);
      found[found.length - 1].under = layersFmt.who(by[0]);
    }
    for (const ov of (cv.result && cv.result.overlays) || []) {
      if (ov.transparent) add(ov.testID ? ov : { ...ov, type: layersFmt.who(ov) }, 'touch-blocker', `draws nothing over ${Math.round(ov.coversScreen * 100)}% of the screen but takes the touches there`);
    }
    for (const n of (tm.result && tm.result.nodes) || []) {
      const p = layersFmt.touchProblem(n, { verify: true });
      if (p.problem) add(n, 'touch', p.problem);
      if (p.a11y.length && !n.disabled) add(n, 'a11y', p.a11y.join('; '));
    }
    let kept = found, allowed = 0;
    if (o.allow) ({ kept, allowed } = allowNodes(found, o.allow));
    // Many elements with the same problem (under one open sheet, the same missing a11y role): one line.
    const groups = new Map();
    const keyOf = (f) => (f.kind === 'covered' ? `covered\u0000${f.under}` : f.kind === 'a11y' ? `a11y\u0000${f.problem}` : null);
    for (const f of kept) if (keyOf(f)) groups.set(keyOf(f), [...(groups.get(keyOf(f)) || []), f]);
    for (const list of groups.values()) {
      if (list.length < 4) continue;
      const names = list.map((f) => f.testID || (f.text ? `"${f.text}"` : f.type));
      const what = list[0].kind === 'covered' ? `hidden under ${list[0].under}` : list[0].problem;
      const first = kept.indexOf(list[0]);
      for (const f of list) kept.splice(kept.indexOf(f), 1);
      kept.splice(first, 0, { kind: list[0].kind, verdict: list[0].kind, type: `${list.length} elements`, problem: `${what}: ${names.slice(0, 4).join(', ')}${list.length > 4 ? ` and ${list.length - 4} more` : ''}`, members: list.map((f) => f.testID || f.text || f.type) });
    }
    if (kept.length) process.exitCode = 1;
    if (o.json) return console.log(JSON.stringify({ device: dev, ok: kept.length === 0, problems: kept.map(({ verdict, ...rest }) => rest), allowed }, null, 2));
    const { c } = format;
    const lines = [`${dev} · check · ${kept.length ? c.red(`${kept.length} problem${kept.length === 1 ? '' : 's'}`) : c.green('no problems')}`];
    for (const f of kept) lines.push(`  ${c.yellow(f.kind.padEnd(16))} ${c.cyan(f.testID || (f.text ? `"${f.text}"` : f.type) || '?')}  ${f.problem}`);
    if (allowed) lines.push(c.dim(`${allowed} allowed by --allow`));
    return console.log(lines.join('\n'));
  }

  if (cmd === 'layers' || cmd === 'covered' || cmd === 'press' || cmd === 'touches' || (cmd === 'swipe' && !o.back) || cmd === 'pinch' || cmd === 'gesture') {
    const waitMs = Number(o.wait) * 1000;
    const ask = (c, params, dev = device) => query({ port, device: dev, cmd: c, params, waitMs });
    const sleepMs = (ms) => new Promise((r) => setTimeout(r, ms));
    const point = (text, flag) => {
      const m = /^\s*(-?\d*\.?\d+)\s*,\s*(-?\d*\.?\d+)\s*$/.exec(text || '');
      if (!m) throw new Error(`${flag} must be x,y in pt/dp, e.g. ${flag} 200,400`);
      return { x: Number(m[1]), y: Number(m[2]) };
    };
    // The middle of the visible part of the element with this exact test id (see src/target.js).
    // The last full read (every node), so a gesture right after finding its target reads once.
    let fullRead = null;
    const readAll = async (dev) => {
      const m = await ask('measure', { visibleOnly: false }, dev);
      fullRead = { m, at: Date.now() };
      return m;
    };
    const centerOf = async (id) => {
      let m = await readAll();
      // Right after a navigation the new screen may not be mounted yet: look once more.
      if (!((m.result && m.result.joined) || []).some((j) => j.testID === id)) {
        await sleepMs(500);
        m = await readAll();
      }
      const pick = () => chooseCopy(m.result && m.result.joined, id, o.index !== undefined ? wholeNumber(o.index, '--index') : undefined);
      let { node: j, note } = pick();
      // Just mounted (its view not created yet) or inside a parent fading in (a screen swapping its
      // placeholder): read again shortly before refusing.
      for (let i = 0; j && ((j.status === 'hidden' && i < 1) || (j.status === 'not-mounted' && i < 3)); i++) {
        await sleepMs(150);
        m = await readAll();
        ({ node: j, note } = pick());
      }
      if (note) process.stderr.write(format.c.dim(note) + '\n');
      // Only the visible part can be touched: a finger cannot reach an element below the fold.
      const r = (j.native && j.native.screenVisibleRect) || textRun(j);
      if (!(r && r.w > 0 && r.h > 0)) {
        const f = j.native && j.native.screenFrame;
        const where = j.status === 'detached' ? ' (on a screen that is not shown: an inactive tab, or under another screen)' : f ? ` (at y ${Math.round(f.y * 10) / 10}, height ${Math.round(f.h * 10) / 10})` : '';
        throw refusal(`"${id}" is ${j.status || 'not visible'}${where}: nothing of it is on screen to touch. ${reachAdvice(j.status)}.`, { status: j.status });
      }
      return { at: { x: r.x + r.w / 2, y: r.y + r.h / 2 }, node: j, tag: j.tag, device: m.device };
    };

    // Scroll views under a point, with their offsets: what a swipe there moves.
    const scrollersAt = (pt, nodes) => {
      const seen = new Set();
      return nodes.filter((n) => n.native && n.native.scroll && /ScrollView|FlatList|SectionList|RecyclerView/i.test(String(n.type || '')) && n.native.screenVisibleRect && (() => {
        const r = n.native.screenVisibleRect;
        return pt.x >= r.x && pt.y >= r.y && pt.x < r.x + r.w && pt.y < r.y + r.h;
      })()).filter((n) => {
        // One native scroll view can be listed under several React hosts: keep it once.
        const key = JSON.stringify(n.native.screenFrame);
        if (seen.has(key)) return false;
        seen.add(key);
        return true;
      }).map((n) => ({ id: n.testID || n.type, tag: n.tag, offset: n.native.contentOffset || { x: 0, y: 0 } }));
    };
    const r1 = (v) => Math.round(v * 10) / 10;
    // Plays a gesture natively and reports what moved: scroll offsets before, right after the
    // fingers lift, and once any fling has settled; the target's frame before and after.
    const play = async (spec, { start, target, dev = device } = {}) => {
      const waitMs = Number(o.wait) * 1000;
      // One read before: what is on screen, the target's frame and the scroll views under the
      // start (the read that found the target, when it is fresh).
      const m0 = fullRead && Date.now() - fullRead.at < 1500 ? fullRead.m : await readAll(dev);
      const d = m0.device || dev;
      const joined0 = (m0.result && m0.result.joined) || [];
      const before = start ? scrollersAt(start, joined0) : [];
      let targetGone = false;
      const look = (joined) => {
        let frame = null;
        if (target) {
          const copies = joined.filter((j) => j.testID === target);
          if (!copies.length) targetGone = true;
          else {
            const j = chooseCopy(copies, target, o.index !== undefined ? wholeNumber(o.index, '--index') : undefined).node;
            frame = j && j.native ? j.native.screenFrame : null;
          }
        }
        return { state: afterDiff.state(joined), frame };
      };
      const lookBefore = look(joined0);
      const frameBefore = lookBefore.frame;
      // A finger off screen is never delivered (iOS drops it, Android the whole gesture): refuse.
      const sc = m0.result && m0.result.screen;
      if (sc && sc.w > 0 && sc.h > 0) {
        for (const st of spec.strokes || []) {
          const off = (st.points || []).find((p) => !(p.x >= 0 && p.y >= 0 && p.x <= sc.w && p.y <= sc.h));
          if (off) throw refusal(`a finger would be off screen at ${r1(off.x)},${r1(off.y)} (the screen is ${r1(sc.w)}×${r1(sc.h)}): no touch there reaches the app. Move it (--at) or make it smaller (--span).`, { status: 'off-screen', at: { x: off.x, y: off.y } });
        }
      }
      // The gesture, then the device itself waits until nothing on screen moves (a fling, a pager
      // snapping, a transition, a re-render) and reads the scroll views at release and at rest.
      const tags = before.map((b) => b.tag).filter((t) => Number.isInteger(t) && t > 0);
      // The label names this interaction in a running `uitq perf` recording.
      const label = [cmd, ...positionals.slice(1)].join(' ').slice(0, 200);
      const res = await query({ port, device: d, cmd: 'gesture', params: { ...spec, label, settle: { maxMs: 3000, quietMs: 130, scroll: tags } }, waitMs: Math.max(waitMs, 15000) });
      const r = res.result || {};
      if (r.ok !== true) throw new Error(r.error || res.error || 'gesture failed');
      // Nothing was delivered: whatever the read after shows, no finger touched the app.
      if (r.events === 0) process.exitCode = 1;
      const settle = r.settle || {};
      const at = (list) => (list || []);
      const pickOffset = (list, b) => {
        const m = at(list).find((x) => x.tag === b.tag);
        return m ? { ...b, offset: m.offset } : { ...b, gone: true };
      };
      const atRelease = before.map((b) => pickOffset(settle.scrollAtRelease, b));
      const settled = before.map((b) => pickOffset(settle.scrollAfter, b));
      // One read after, on a screen that holds still.
      targetGone = false;
      const m1 = await ask('measure', { visibleOnly: false }, d);
      const lookAfter = look((m1.result && m1.result.joined) || []);
      const frameAfter = lookAfter.frame;
      const changes = afterDiff.diff(lookBefore.state, lookAfter.state);
      changes.errors = afterDiff.errorsSince(m0.result, m1.result);
      // The app threw during it (a red screen in development): a finding, exit 1. Logged errors
      // (console.error, React's warnings) are printed only.
      if (changes.errors.some((e) => e.thrown) && !process.exitCode) process.exitCode = 1;
      return { device: res.device, gesture: r, scroll: before.map((b) => {
        const rel = atRelease.find((x) => x.tag === b.tag);
        const end = settled.find((x) => x.tag === b.tag);
        return { id: b.id, before: b.offset, atRelease: rel && !rel.gone ? rel.offset : undefined, after: end && !end.gone ? end.offset : undefined, gone: !!(end && end.gone) };
      }), frame: target ? { before: frameBefore, after: frameAfter, gone: targetGone } : undefined, dragTakers: [], changes: { ...changes, still: settle.still !== false } };
    };
    const playLines = (r, what, { scale = false } = {}) => {
      const { c } = format;
      const rate = r.gesture.durationMs > 0 ? Math.round((r.gesture.events / r.gesture.durationMs) * 1000) : 0;
      const display = r.gesture.refreshHz ? ` · display ${r.gesture.refreshHz} Hz, finger sampled at ${r.gesture.sampleHz} Hz` : '';
      const lines = [`${r.device} · ${what} · ${r.gesture.durationMs} ms, ${r.gesture.events} touch events (${rate}/s) over ${r.gesture.frames} frames${display}`];
      if (r.gesture.events === 0) lines.push(c.yellow('  no touch event was delivered: the app saw nothing of this gesture'));
      for (const s of r.scroll) {
        if (s.gone) {
          lines.push(c.yellow(`  ${s.id || 'the scroll view'} is gone after the gesture: the screen changed (it navigated, or popped)`));
          continue;
        }
        if (!s.after) continue;
        const dy = Math.abs(s.after.y - s.before.y) < 0.5 ? 0 : s.after.y - s.before.y, dx = Math.abs(s.after.x - s.before.x) < 0.5 ? 0 : s.after.x - s.before.x;
        const fling = s.atRelease ? Math.hypot(s.after.x - s.atRelease.x, s.after.y - s.atRelease.y) : 0;
        lines.push(`  ${c.cyan(s.id)} scrolled ${dx ? `x ${r1(s.before.x)} → ${r1(s.after.x)} ` : ''}y ${r1(s.before.y)} → ${r1(s.after.y)}${dy || dx ? (fling >= 1 ? c.dim(` · kept moving ${r1(fling)} after release`) : '') : fling >= 1 ? c.dim(` (ended where it started: it was ${r1(fling)} away at release and came back, e.g. a bounce or a snap)`) : c.dim(' (did not move)')}`);
      }
      const still = r.scroll.length && r.scroll.every((s) => !s.gone && s.after && Math.abs(s.after.x - s.before.x) < 0.5 && Math.abs(s.after.y - s.before.y) < 0.5);
      // A guess from the layout; when the platform recorded who took the gesture, that is printed instead.
      if ((r.dragTakers || []).length && !(r.gesture.recognizers || []).length) lines.push((still ? c.yellow : c.dim)(`  a drag starting there goes to ${r.dragTakers.map((t) => `${layersFmt.who(t)} (${t.gesture})`).join(', ')}${still ? ': it took this one, not the scroll view' : ''}`));
      if (r.frame && r.frame.gone) lines.push(c.yellow('  the target is gone after the gesture: the screen changed'));
      if (r.frame && r.frame.before && r.frame.after) {
        const b = r.frame.before, a = r.frame.after;
        const moved = [b.x - a.x, b.y - a.y, b.w - a.w, b.h - a.h].some((v) => Math.abs(v) >= 0.5);
        if (moved || scale) lines.push(`  frame ${r1(b.x)},${r1(b.y)} ${r1(b.w)}×${r1(b.h)} → ${r1(a.x)},${r1(a.y)} ${r1(a.w)}×${r1(a.h)}${scale && b.w ? ` (scale ${Math.round((a.w / b.w) * 1000) / 1000})` : ''}`);
      }
      // Who took it, as the platform recorded it while the fingers moved.
      const recs = r.gesture.recognizers || [];
      const took = recs.filter((x) => x.took), lost = recs.filter((x) => !x.took);
      if (took.length) lines.push(`  taken by ${took.map((x) => `${x.kind} on ${x.view} (${x.states.join(' → ')})`).join(', ')}`);
      if (lost.length) lines.push(c.dim(`  did not take it: ${lost.map((x) => `${x.kind} on ${x.view} (${x.states.join(' → ')})`).join(', ')}`));
      if (r.changes) lines.push(...afterDiff.lines(r.changes, c));
      return lines.join('\n');
    };
    const num = (v, flag, dflt) => {
      if (v === undefined) return dflt;
      if (!/^-?\d*\.?\d+$/.test(v)) throw new Error(`${flag} must be a number`);
      return Number(v);
    };
    // The element (its visible part) or the screen: where a gesture starts and what "50%" means.
    const areaOf = async (id) => {
      if (id) {
        const c = await centerOf(id);
        const r = c.node.native.screenVisibleRect;
        return { at: c.at, rect: r, device: c.device };
      }
      const l = await ask('layers', { at: { x: 1, y: 1 } });
      const sc = l.result && l.result.screen;
      if (!(sc && sc.w > 0 && sc.h > 0)) throw new Error('the app did not report its screen size; pass a test id or --at x,y');
      return { at: { x: sc.w / 2, y: sc.h / 2 }, rect: { x: 0, y: 0, w: sc.w, h: sc.h }, device: l.device };
    };

    if (cmd === 'gesture') {
      const text = o.file ? require('fs').readFileSync(o.file, 'utf8') : positionals[1];
      if (!text) throw new Error("Usage: uitq gesture '{\"strokes\":[{\"points\":[{\"t\":0,\"x\":200,\"y\":600},{\"t\":300,\"x\":200,\"y\":200}]}]}' | --file path");
      let spec;
      try { spec = JSON.parse(text); } catch { throw new Error('the gesture is not valid JSON'); }
      const start = spec.strokes && spec.strokes[0] && spec.strokes[0].points && spec.strokes[0].points[0];
      const r = await play(spec, { start: start && { x: start.x, y: start.y } });
      if (o.json) return console.log(JSON.stringify(r, null, 2));
      return console.log(playLines(r, `gesture, ${spec.strokes.length} finger stroke${spec.strokes.length === 1 ? '' : 's'}`));
    }

    if (cmd === 'swipe') {
      const id = positionals[1] || o.testID;
      const opts = {
        duration: num(o.duration, '--duration', 300),
        ease: o.ease,
        release: o.release || (o.moves ? 'hold' : 'fling'),
        holdStart: num(o['hold-start'], '--hold-start', 0),
        holdEnd: num(o['hold-end'], '--hold-end', 150),
      };
      let spec, start, what;
      if (o.dismiss) {
        // A sheet dismissed by a person: grab it near its top edge and fling it down past the bottom.
        if (!id) throw new Error('Usage: uitq swipe <sheet testID> --dismiss');
        const area = await areaOf(id);
        const l = await ask('layers', { at: { x: 1, y: 1 } });
        const sc = (l.result && l.result.screen) || { w: area.rect.x + area.rect.w, h: area.rect.y + area.rect.h };
        start = { x: area.rect.x + area.rect.w / 2, y: area.rect.y + Math.min(24, area.rect.h / 4) };
        const end = { x: start.x, y: Math.min(sc.h - 2, start.y + Math.max(area.rect.h, sc.h * 0.5)) };
        spec = gestures.path([start, end], { ...opts, duration: num(o.duration, '--duration', 250), release: 'fling' });
        what = `dismiss ${id}: drag ${r1(start.x)},${r1(start.y)} → ${r1(end.x)},${r1(end.y)}, fling`;
      } else if (o.moves) {
        const area = await areaOf(id);
        start = o.at ? gestures.point(o.at, '--at') : area.at;
        spec = gestures.moves(start, o.moves, area.rect, { ...opts, repeat: num(o.repeat, '--repeat', 1), ease: o.ease || 'ease-in-out' });
        what = `moves "${o.moves}"${o.repeat ? ` × ${o.repeat}` : ''} from ${r1(start.x)},${r1(start.y)}, release ${opts.release}`;
      } else {
        const pts = o.path ? o.path.trim().split(/\s+/).map((t) => gestures.point(t, '--path')) : [];
        if (!pts.length) {
          if (!o.from && !id) throw new Error('Usage: uitq swipe --from x,y --to x,y | --path "x,y x,y ..." | <testID> --moves "up 50%, down 50%" [--repeat n]');
          const from = o.from ? gestures.point(o.from, '--from') : (await areaOf(id)).at;
          if (!o.to) throw new Error('--to x,y is required with --from or a test id');
          pts.push(from, gestures.point(o.to, '--to'));
        }
        start = pts[0];
        spec = gestures.path(pts, opts);
        what = `swipe ${pts.map((p) => `${r1(p.x)},${r1(p.y)}`).join(' → ')} in ${opts.duration} ms (${opts.ease || 'linear'}), release ${opts.release}`;
      }
      const r = await play(spec, { start });
      if (o.json) return console.log(JSON.stringify({ ...r, spec }, null, 2));
      return console.log(playLines(r, what));
    }

    if (cmd === 'pinch') {
      const id = positionals[1] || o.testID;
      const area = await areaOf(id);
      const center = { ...(o.at ? gestures.point(o.at, '--at') : area.at) };
      // Android's ScaleGestureDetector ignores fingers closer than about 27 mm (~170 dp): start and
      // end at least 180 apart unless --span says otherwise.
      const scaleArg = num(o.scale, '--scale', 2);
      let span = num(o.span, '--span', Math.max(180 / Math.min(1, scaleArg), Math.min(area.rect.w, area.rect.h) * 0.45));
      // The default places both fingers on screen: the middle moves along the element's visible part
      // (a box at the screen's edge), then the span shrinks. An explicit --at or --span is played as
      // given (refused when a finger would be off screen).
      const sc = !o.at && o.span === undefined ? (await ask('layers', { at: { x: 1, y: 1 } })).result?.screen : null;
      if (sc && sc.w > 0 && !o.rotate) {
        const half = (span * Math.max(1, scaleArg)) / 2;
        const lo = Math.max(half + 1, area.rect.x), hi = Math.min(sc.w - half - 1, area.rect.x + area.rect.w);
        if (lo <= hi) center.x = Math.min(Math.max(center.x, lo), hi);
        else span = Math.max(20, (2 * (Math.min(center.x, sc.w - center.x) - 1)) / Math.max(1, scaleArg));
      }
      const spec = gestures.pinch(center, { scale: num(o.scale, '--scale', 2), span, rotate: num(o.rotate, '--rotate', 0), duration: num(o.duration, '--duration', 400), ease: o.ease || 'ease-in-out' });
      const r = await play(spec, { target: id });
      if (o.json) return console.log(JSON.stringify({ ...r, spec }, null, 2));
      return console.log(playLines(r, `pinch at ${r1(center.x)},${r1(center.y)}: fingers ${r1(span)} → ${r1(span * num(o.scale, '--scale', 2))} apart${o.rotate ? `, turning ${o.rotate}°` : ''}`, { scale: true }));
    }

    if (cmd === 'layers') {
      const target = positionals[1] || o.testID;
      const at = o.at ? point(o.at, '--at') : target ? (await centerOf(target)).at : null;
      if (!at) throw new Error('Usage: uitq layers <testID> | --at x,y');
      const res = await ask('layers', { at });
      if (o.json) return console.log(JSON.stringify(res, null, 2));
      if (res.result && res.result.error) throw new Error(res.result.error);
      return console.log(layersFmt.layers(res, format.c));
    }

    if (cmd === 'covered') {
      const params = { min: o.min !== undefined ? Number(o.min) / (Number(o.min) > 1 ? 100 : 1) : 0.01 };
      if (!Number.isFinite(params.min)) throw new Error('--min must be a share (0.05) or a percentage (5)');
      if (o.testID) params.match = { testID: o.testID };
      if (o.all) params.all = true;
      const res = await ask('covered', params);
      let allowed = 0;
      if (o.allow && res.result && Array.isArray(res.result.nodes)) ({ kept: res.result.nodes, allowed } = allowNodes(res.result.nodes, o.allow));
      // Matches that are not on screen were not judged: say which, instead of "nothing is drawn over".
      let skipped = [];
      if (o.testID) {
        const m = await ask('measure', { visibleOnly: false, match: { testID: o.testID } });
        const found = (m.result && m.result.joined) || [];
        skipped = found.filter((j) => !['visible', 'clipped', 'covered', 'keyboard'].includes(j.status)).map((j) => ({ testID: j.testID, status: j.status }));
        const statuses = (list) => {
          const counts = {};
          for (const j of list) counts[j.status] = (counts[j.status] || 0) + 1;
          return Object.entries(counts).map(([k, n]) => (n > 1 ? `${n} ${k}` : k)).join(', ');
        };
        if (!found.length || skipped.length === found.length) {
          const why = found.length ? `${o.testID} is ${statuses(skipped)}: not on screen, so nothing was judged` : `no element has testID "${o.testID}"`;
          if (o.json) return console.log(JSON.stringify({ ...res, notJudged: why, skipped }, null, 2));
          console.log(`${res.device} · covered\n${format.c.yellow(why)}`);
          process.exitCode = 2;
          return;
        }
      }
      if (o.json) return console.log(JSON.stringify({ ...res, ...(allowed ? { allowed } : {}), ...(skipped.length ? { skipped } : {}) }, null, 2));
      console.log(layersFmt.covered(res, format.c, { allowed }));
      if (skipped.length) console.log(format.c.yellow(`not judged (not on screen): ${skipped.map((j) => `${j.testID} (${j.status})`).join(', ')}`));
      const r = res.result || {};
      if ((r.nodes || []).some((n) => n.coverage && (n.coverage.opaque > 0 || n.coverage.unknown > 0)) || (r.zConflicts || []).length) process.exitCode = 1;
      return;
    }

    // A native touch, like a finger: down, hold, optional drag, then up (or cancel, which fires no
    // onPress). Styles are read before, while held, and after, and compared.
    const pressOnce = async (id, { at, hold, drag, steps, cancel, quiet, tag }) => {
      const dev = device;
      // With a test id, the core says how the hit view and the receiver relate to it (self, inside,
      // ancestor, unrelated): no full-tree read is needed to tell a press on it from a cover.
      const which = tag != null ? { targetTag: tag } : o.index !== undefined ? { targetIndex: wholeNumber(o.index, '--index') } : {};
      const layer = await ask('layers', id ? { at, target: id, ...which } : { at }, dev);
      const tc = layer.result && layer.result.target && layer.result.target.count;
      if (id && tc > 1 && o.index === undefined && tag == null) throw new Error(`${tc} elements have testID "${id}"; add --index 0..${tc - 1} to choose one`);
      if (layer.result && layer.result.screen) {
        const sc = layer.result.screen;
        if (at.x < 0 || at.y < 0 || at.x >= sc.w || at.y >= sc.h) throw new Error(`${at.x},${at.y} is outside the ${sc.w}×${sc.h} screen`);
      }
      // Reading every style takes the UI thread for a few frames. While a trace records, the press
      // reads none (the trace has the values), so the press does not cause the drops it measures.
      const traces = await ask('trace', { action: 'list' }, layer.device).catch(() => null);
      const recording = ((traces && traces.result && traces.result.recordings) || []).filter((t) => t.status === 'recording').map((t) => t.tag);
      const light = recording.length > 0;
      const stylesNow = (d) => (light ? Promise.resolve(null) : ask('styles', { visibleOnly: false }, d));
      const prediction = layer.result && layer.result.touch;
      const target = (layer.result && layer.result.target) || null;
      const targetTag = target && target.found ? target.tag : null;
      // Which elements count as the target, inside it, or around it (for style changes). The full
      // tree is read only when styles are read too; while a trace records, the relation from the
      // core is enough.
      let nodes = [];
      if (targetTag != null && !light) nodes = ((await ask('measure', { visibleOnly: false }, layer.device)).result || {}).joined || [];
      const targetNode = targetTag != null ? nodes.find((n) => n.tag === targetTag) || { tag: targetTag } : null;
      const related = { self: new Set(targetTag != null ? [targetTag] : []), ancestors: new Set((targetNode && targetNode.ancestors) || []), inside: new Set() };
      for (const n of nodes) if (targetTag != null && (n.ancestors || []).includes(targetTag)) related.inside.add(n.tag);
      for (const k of ['hit', 'receiver']) {
        const w = prediction && prediction[k];
        if (w && w.tag != null && w.relation === 'inside') related.inside.add(w.tag);
        if (w && w.tag != null && w.relation === 'ancestor') related.ancestors.add(w.tag);
      }
      // A press on an element under a sheet or scrim lands on that cover and, released, fires it.
      const coverHit = targetTag != null && prediction && prediction.hit && prediction.hit.relation === 'unrelated';
      if (coverHit && !cancel && !o.force) {
        throw new Error(`${id} is under ${layersFmt.who(prediction.hit)}: a press here would ${prediction.receiver ? `press ${layersFmt.who(prediction.receiver)}` : 'land on it'} instead. Add --cancel to probe without firing it, or --force to press anyway.`);
      }
      const before = await stylesNow(layer.device);
      // Without a drag the platform lifts the finger itself at down + hold (cancel: a cancelled touch),
      // so the reads made while it is down cannot stretch the hold (into a long press).
      const timed = !drag;
      const down = await ask('touch', { phase: 'down', x: at.x, y: at.y, label: `press ${id || `${Math.round(at.x)},${Math.round(at.y)}`}`.slice(0, 200), ...(timed ? { liftAfterMs: hold, liftPhase: cancel ? 'cancel' : 'up' } : {}) }, layer.device);
      if (!down.result || down.result.ok !== true) throw new Error((down.result && down.result.error) || 'touch down failed');
      const downAt = Date.now();
      // Whatever fails from here on, the finger is lifted (cancel), never left down.
      let lifted = false;
      const lift = async () => { if (!lifted) { lifted = true; await ask('touch', { phase: 'cancel', x: at.x, y: at.y }, layer.device).catch(() => {}); } };
      try {
      // Who holds the touch first (a JS-only read: the UI thread stays free), then the pressed styles
      // once React Native has drawn them (a couple of frames after the down).
      await sleepMs(Math.min(hold / 4, 40));
      const touchNodes = [];
      let jsResponder = null;
      let responderReadable = false;
      {
        const r = (await ask('pressstate', {}, layer.device)).result || {};
        touchNodes.push(...(r.nodes || []));
        jsResponder = r.responder || null;
        responderReadable = !!r.responderReadable;
      }
      const respondedLate = timed && Date.now() - downAt > hold;
      await sleepMs(Math.max(0, Math.min(hold / 2, 60) - (Date.now() - downAt)));
      const during = respondedLate ? null : await stylesNow(layer.device);
      // A read that came back after the lift did not see the press held.
      const heldUnseen = timed && (respondedLate || Date.now() - downAt > hold);
      const pressing = touchNodes.filter((n) => n.pressState).map((n) => ({ tag: n.tag, testID: n.testID, type: n.type, pressState: n.pressState }));
      if (jsResponder && jsResponder.tag != null) {
        const known = pressing.find((p) => p.tag === jsResponder.tag);
        if (known) known.pressState = known.pressState.startsWith('RESPONDER_ACTIVE') ? known.pressState : 'RESPONDER_ACTIVE (JS responder)';
        else pressing.push({ tag: jsResponder.tag, testID: jsResponder.testID, type: jsResponder.type, pressState: 'RESPONDER_ACTIVE (JS responder)' });
      }
      if (drag) {
        for (let i = 1; i <= steps; i++) {
          const x = at.x + ((drag.x - at.x) * i) / steps, y = at.y + ((drag.y - at.y) * i) / steps;
          await ask('touch', { phase: 'move', x, y }, layer.device);
          await sleepMs(16);
        }
      }
      let up;
      if (timed) {
        up = await ask('touch', { phase: 'await' }, layer.device);
      } else {
        await sleepMs(Math.max(0, hold - (Date.now() - downAt)));
        const end = drag || at;
        up = await ask('touch', { phase: cancel ? 'cancel' : 'up', x: end.x, y: end.y }, layer.device);
      }
      // Another touch replaced this press before its lift: that touch has the finger now, so this
      // press must not cancel it.
      const replaced = !!(up.result && up.result.replaced);
      lifted = replaced || (up.result && up.result.ok === true);
      await sleepMs(cancel ? 150 : 350);
      // Read "after" once styles stop changing (a spring back to rest), not mid-motion.
      let after = await stylesNow(layer.device);
      for (let waited = 0; after && waited < 1500; waited += 120) {
        await sleepMs(120);
        const next = await stylesNow(layer.device);
        const moving = layersFmt.styleChanges(after, next).length > 0;
        after = next;
        if (!moving) break;
      }
      const held = heldUnseen ? [] : layersFmt.styleChanges(before, during);
      const released = layersFmt.styleChanges(before, after);
      const targetEntry = touchNodes.find((n) => n.tag === targetTag);
      const heldMs = up.result && up.result.heldMs;
      const v = layersFmt.verdict({ target: id || `${at.x},${at.y}`, prediction, held, related, pressing, drag: !!drag, disabled: !!(targetEntry && targetEntry.disabled) || !!(target && target.disabled), holdMs: typeof heldMs === 'number' ? heldMs : hold });
      // Only Pressable / Touchable* expose who holds the touch; a plain View responder does not.
      const observable = targetTag == null || responderReadable || pressing.some((p) => p.tag === targetTag);
      const warnings = [];
      if (replaced) warnings.push('another touch replaced this press before it lifted (that touch keeps the finger; this one was not lifted or cancelled)');
      if (heldUnseen) warnings.push(`the app answered after the ${hold} ms hold ended, so the pressed state was not observed while held (try --hold 400)`);
      // Longer than asked (the UI thread was busy); past the long-press delay only matters when the asked hold was not.
      if (typeof heldMs === 'number' && heldMs > hold + 50) warnings.push(`held ${heldMs} ms instead of ${hold} ms (the UI thread was busy)${heldMs >= 500 && hold < 500 ? ': long enough to count as a long press' : ''}`);
      return { device: layer.device, at, prediction, down: down.result, up: up.result, held, released, verdict: v, quiet, stylesSkipped: light ? recording : null, responderObservable: observable, ...(warnings.length ? { warnings } : {}) };
      } finally {
        await lift();
      }
    };

    if (cmd === 'press') {
      const id = positionals[1] || o.testID;
      const center = id ? await centerOf(id) : null;
      const at = o.at ? point(o.at, '--at') : center ? center.at : null;
      if (!at) throw new Error('Usage: uitq press <testID> | --at x,y [--hold ms] [--drag x,y [--steps n]] [--cancel]');
      const hold = o.hold !== undefined ? wholeNumber(o.hold, '--hold') : 200;
      const drag = o.drag ? point(o.drag, '--drag') : null;
      const steps = o.steps !== undefined ? Math.max(1, wholeNumber(o.steps, '--steps')) : 8;
      const tapCount = num(o.taps, '--taps', 1);
      if (tapCount > 1) {
        // Several taps (a double tap): played natively so the timing is a finger's.
        const spec = gestures.taps(at, { count: tapCount, interval: num(o.interval, '--interval', 120), hold: o.hold !== undefined ? hold : 60 });
        const r = await play(spec, { target: id });
        if (o.json) return console.log(JSON.stringify(r, null, 2));
        return console.log(playLines(r, `${tapCount} taps at ${r1(at.x)},${r1(at.y)}${id ? ` on ${id}` : ''}`));
      }
      const r = await pressOnce(id, { at, hold: Math.min(hold, 30000), drag, steps, cancel: o.cancel, tag: center && !o.at ? center.tag : undefined });
      if (o.json) return console.log(JSON.stringify(r, null, 2));
      const { c } = format;
      const lines = [`${r.device} · ${o.cancel ? 'pressed and cancelled' : 'pressed'} ${c.cyan(id || '')} at ${Math.round(at.x * 10) / 10},${Math.round(at.y * 10) / 10} ${r.up && typeof r.up.heldMs === 'number' ? `for ${r.up.heldMs} ms` : r.up && r.up.replaced ? '(replaced before it lifted)' : ''}${drag ? `, dragged to ${drag.x},${drag.y}` : ''} · native touch on ${r.down.view || r.down.window}`];
      lines.push(...layersFmt.touchLines(r.prediction, c, { holdMs: r.up && typeof r.up.heldMs === 'number' ? r.up.heldMs : hold }));
      if (r.verdict.responders.length) lines.push(`Responder while held: ${c.bold(r.verdict.responders.join(', '))}`);
      else if (!r.responderObservable) lines.push(c.dim(`Responder while held: not readable for ${id} (only Pressable / Touchable* expose it; a plain View responder does not). Judge by the style changes below.`));
      if (r.stylesSkipped) lines.push(c.dim(`Styles not read: trace ${r.stylesSkipped.join(', ')} is recording (reads would take the UI thread); read the changes from its dump.`));
      else {
        lines.push(r.held.length ? 'While held (pressed state):' : c.dim('While held: no element changed its rendered style.'));
        lines.push(...layersFmt.changeLines(r.held, c));
        lines.push(r.released.length ? `After ${o.cancel ? 'cancel' : 'release'}:` : c.dim(`After ${o.cancel ? 'cancel' : 'release'}: no rendered style changed.`));
        lines.push(...layersFmt.changeLines(r.released, c));
      }
      if (r.verdict.note) lines.push(c.yellow(r.verdict.note));
      for (const w of r.warnings || []) lines.push(c.yellow(w));
      if (r.verdict.conflict) {
        lines.push(c.red(`CONFLICT: ${r.verdict.conflict}`));
        process.exitCode = 1;
      }
      return console.log(lines.join('\n'));
    }

    // touches: every element with touch handlers, the touch at its middle, and who gets it.
    let map = await ask('touchmap', o.testID ? { match: { testID: o.testID } } : {});
    // Nothing touchable usually means the screen is mid-navigation or not rendered yet: ask again.
    if (!((map.result && map.result.nodes) || []).length) {
      await sleepMs(800);
      map = await ask('touchmap', o.testID ? { match: { testID: o.testID } } : {});
    }
    const list = (map.result && map.result.nodes) || [];
    const rows = [];
    for (const n of list) {
      const t = n.touch || {};
      const receiver = t.receiver;
      const { problem, note, a11y, spoken } = layersFmt.touchProblem(n, { verify: o.verify });
      const row = { testID: n.testID, type: n.type, owner: n.owner, at: n.at, atReason: n.atReason, hit: t.hit, receiver, role: n.role, label: n.label || null, spoken: spoken || null, disabled: !!n.disabled, coveredBy: n.coveredBy, problem, note, a11y };
      if (o.verify && n.testID && !note) {
        const r = await pressOnce(n.testID, { at: n.at, hold: 150, cancel: true, tag: n.tag });
        row.verified = { reacted: r.verdict.reacted, responders: r.verdict.responders, conflict: r.verdict.conflict, observable: r.responderObservable };
        if (r.verdict.conflict) row.problem = r.verdict.conflict;
      }
      rows.push(row);
    }
    // Same shape as every other command ({device, result}); top-level rows kept for older scripts.
    if (o.json) {
      const result = { rows, dragHosts: (map.result && map.result.dragHosts) || [], devOverlay: (map.result && map.result.devOverlay) || null };
      return console.log(JSON.stringify({ device: map.device, ok: true, result, rows }, null, 2));
    }
    const { c } = format;
    const bad = rows.filter((r) => r.problem);
    if (!rows.length) {
      console.log(`${map.device} · ${format.c.yellow('no touchable elements on screen')}${o.testID ? ` matching ${o.testID}` : ''}: nothing was checked. The screen may be mid-navigation or not rendered; run it again.`);
      process.exitCode = 1;
      return;
    }
    const unlabeled = rows.filter((r) => r.a11y.length).length;
    console.log(`${map.device} · ${rows.length} touchable element${rows.length === 1 ? '' : 's'} · ${bad.length ? c.red(`${bad.length} conflict${bad.length === 1 ? '' : 's'}`) : c.green('no conflicts')}${unlabeled ? ` · ${c.yellow(`${unlabeled} with accessibility issues`)}` : ''}${o.verify ? ' · each pressed and cancelled natively' : ''}`);
    for (const r of rows) {
      const name = c.cyan(r.testID || r.type);
      const verified = r.verified
        ? c.dim(` · responder while held: ${r.verified.responders.join(', ') || (r.verified.observable ? 'none seen' : 'not readable (plain View responder)')}`)
        : '';
      const a11y = r.a11y.length ? c.yellow(` · a11y: ${r.a11y.join(', ')}`) : c.dim(` · ${[r.role, r.spoken && `"${String(r.spoken).slice(0, 40)}"`].filter(Boolean).join(' ')}`);
      const owner = r.owner ? c.dim(` (${r.owner})`) : '';
      if (r.problem) console.log(`  ${c.red('✗')} ${name}${owner}: ${r.problem}${verified}${a11y}`);
      else if (r.note) console.log(`  ${c.dim('-')} ${name}${owner}: ${c.dim(r.note)}${a11y}`);
      else console.log(`  ${c.green('✓')} ${name}${owner}${verified}${a11y}`);
    }
    const overlay = map.result && map.result.devOverlay;
    if (overlay) {
      const r = overlay.rect || {};
      console.log(c.yellow(`  ${overlay.what} is on screen at ${Math.round(r.x)},${Math.round(r.y)} ${Math.round(r.w)}×${Math.round(r.h)}: touches there go to it, not the app. Dismiss it for clean results.`));
    }
    const drags = (map.result && map.result.dragHosts) || [];
    if (drags.length) {
      console.log(c.dim(`  drags (not taps):`));
      for (const line of dragLines(drags, { platform: String(map.platform || map.device || '').startsWith('ios') ? 'ios' : 'android' })) console.log(c.dim(`    ${line}`));
    }
    if (bad.length) process.exitCode = 1;
    return;
  }

  // Waits until navigation has settled (route and screen positions unchanged, nothing animating).
  const waitSettled = async (dev, limitMs) => {
    const samples = [];
    const t0 = Date.now();
    let device = dev;
    do {
      const [r, sc] = await Promise.all([
        query({ port, device, cmd: 'route', params: {}, waitMs: 5000 }),
        query({ port, device, cmd: 'screens', params: {}, waitMs: 5000 }),
      ]);
      device = r.device || device;
      samples.push(settleNav.sample(r, sc));
      if (settleNav.settled(samples)) return { settled: true, focused: samples[samples.length - 1].focused, settledMs: Date.now() - t0, device };
      await new Promise((res) => setTimeout(res, 100));
    } while (Date.now() - t0 < limitMs);
    return { settled: false, focused: samples.length ? samples[samples.length - 1].focused : null, settledMs: Date.now() - t0, device };
  };

  // swipe --back is the named system gesture: the same as `uitq back`.
  if (cmd === 'route' || cmd === 'nav' || cmd === 'back' || (cmd === 'swipe' && o.back)) {
    const limit = o.within !== undefined ? wholeNumber(o.within, '--within') : 5000;
    const routeOf = async (dev) => (await query({ port, device: dev, cmd: 'route', params: {}, waitMs: 5000 }));
    // A screen still sliding in: its route may not be the one React reports yet. Wait for it first.
    if (cmd !== 'route') {
      const sc = await query({ port, device, cmd: 'screens', params: {}, waitMs: 5000 }).catch(() => null);
      if (sc && ((sc.result && sc.result.screens) || []).some((x) => x.animating)) await waitSettled(sc.device || device, 2000);
    }
    const before = await routeOf(device);
    const dev = before.device || device;
    const was = (before.result && before.result.focused) || null;
    if (cmd === 'route') {
      const r = before.result || {};
      if (o.json) return console.log(JSON.stringify(before, null, 2));
      if (!r.found) {
        console.log(`${dev} · ${format.c.yellow('no navigator found')} (the app does not use React Navigation / expo-router, or has not rendered it yet)`);
        process.exitCode = 2;
        return;
      }
      const lines = [`${dev} · ${format.c.bold(settleNav.routeText(r.focused))}`];
      for (const n of r.navigators || []) lines.push(`  ${n.type}: ${(n.routes || []).map((x, i) => (i === n.index ? format.c.cyan(x.name) : x.name)).join(', ')}`);
      return console.log(lines.join('\n'));
    }
    // Back with nothing to go back to leaves the app (Android) or does nothing: refused, unless --force.
    const isBack = cmd === 'back' || cmd === 'swipe';
    // What is on screen, for a back that closes something without changing the route (a sheet, a
    // Modal), and the Modal on top, if any.
    const onScreen = async () => {
      const m = await query({ port, device: dev, cmd: 'measure', params: { visibleOnly: true }, waitMs: 5000 });
      const joined = (m.result && m.result.joined) || [];
      const modal = joined.find((j) => (/^(RCT)?ModalHostView$|^RNSModalScreen$/.test(String(j.type)) || j.modal === true) && j.status !== 'detached');
      return { state: afterDiff.state(joined), modal: modal && (modal.testID || modal.modalContent || modal.type) };
    };
    const shown = isBack || cmd === 'nav' ? await onScreen() : null;
    // iOS: the screen on top may be presented (a modal / formSheet route, a page sheet). The back
    // swipe belongs to the navigation stack under it; a person pulls the sheet down instead.
    let sheet = null;
    if (isBack && /^ios/.test(dev)) {
      const sc = await query({ port, device: dev, cmd: 'screens', params: {}, waitMs: 5000 }).catch(() => null);
      const list = ((sc && sc.result && sc.result.screens) || []).filter((x) => x.presented && x.frame && x.frame.w > 0 && (x.alpha ?? 1) > 0.01);
      sheet = list.length ? list[list.length - 1] : null;
      if (sheet && !sheet.dismissible && !o.force) {
        throw refusal(`${dev} · ${settleNav.routeText(was)} is presented by UIKit as ${sheet.presentation}${sheet.dismissible === false ? ' and cannot be pulled down' : ''}: no system gesture closes it (only the app's own close button). Add --force to send the back swipe anyway.`, { status: 'presented' });
      }
    }
    if (isBack && !o.force && !sheet) {
      const r = before.result || {};
      const canGoBack = (r.navigators || []).some((n) => n.index > 0);
      // A Modal closes with Android's back key; on iOS a sheet closes by a swipe down, not the edge swipe
      // (which the sheet over the screen takes, even when the stack under it could go back).
      if (shown.modal && /^ios/.test(dev)) {
        throw refusal(`${dev} · ${shown.modal} is a sheet shown over ${settleNav.routeText(was)}: on iOS it closes by a swipe down, not the back swipe. Run uitq swipe <sheet testID> --dismiss, or add --force to send the back swipe anyway.`, { status: 'sheet' });
      }
      if (!shown.modal && (!r.found || !canGoBack)) {
        throw refusal(`${dev} · nothing to go back to (${r.found ? `${settleNav.routeText(was)} is the first screen of every navigator` : 'no navigator found'}): back would ${/^android/.test(dev) ? 'leave the app' : 'do nothing'}. Add --force to send it anyway.`, { status: 'first-screen' });
      }
    }
    let action;
    if (cmd === 'nav') {
      const url = positionals[1];
      if (!url || !/^[a-z][a-z0-9+.-]*:/i.test(url)) throw new Error('Usage: uitq nav <deep link>, e.g. uitq nav myapp://budgets (the app\'s scheme is in app.json)');
      action = await query({ port, device: dev, cmd: 'open', params: { url }, waitMs: 5000 });
    } else if (sheet && sheet.dismissible && !o.force) {
      // A presented sheet: grab it near its top edge and fling it down, as a person closes it.
      const f = sheet.frame;
      const l = await query({ port, device: dev, cmd: 'layers', params: { at: { x: 1, y: 1 } }, waitMs: 5000 });
      const sc = (l.result && l.result.screen) || { w: f.x + f.w, h: f.y + f.h };
      const from = { x: f.x + f.w / 2, y: f.y + Math.min(24, f.h / 4) };
      const to = { x: from.x, y: Math.min(sc.h - 2, from.y + Math.max(f.h * 0.6, sc.h * 0.5)) };
      action = await query({ port, device: dev, cmd: 'gesture', params: { ...gestures.path([from, to], { duration: 250, release: 'fling' }), label: 'back (pull the sheet down)' }, waitMs: 10000 });
    } else if (/^ios/.test(dev)) {
      // iOS has no back button: the edge swipe a person makes (an interactive pop).
      const l = await query({ port, device: dev, cmd: 'layers', params: { at: { x: 1, y: 1 } }, waitMs: 5000 });
      const sc = (l.result && l.result.screen) || { w: 390, h: 844 };
      action = await query({ port, device: dev, cmd: 'gesture', params: { ...gestures.path([{ x: 2, y: sc.h / 2 }, { x: sc.w * 0.75, y: sc.h / 2 }], { duration: 250 }), label: cmd === 'swipe' ? 'swipe --back' : 'back' }, waitMs: 10000 });
    } else {
      action = await query({ port, device: dev, cmd: 'back', params: {}, waitMs: 5000 });
    }
    if (!action.result || action.result.ok !== true) throw new Error((action.result && action.result.error) || `${cmd} failed`);
    const st = await waitSettled(dev, limit);
    const changed = JSON.stringify(st.focused) !== JSON.stringify(was);
    // The route stayed, but back may have closed something in the screen (a sheet, a Modal).
    let closed;
    if (isBack && !changed) {
      const d = afterDiff.diff(shown.state, (await onScreen()).state);
      if (d.disappeared.length || d.screenChanged) closed = d.disappeared;
    }
    // A Modal or a library's open modal (a bottom sheet) shown before and still shown after the route
    // changed: left over from the previous screen, drawn over the new one.
    let leftover;
    if (changed && shown && shown.modal) {
      const now = await onScreen();
      if (now.modal && now.modal === shown.modal) leftover = now.modal;
    }
    const result = { action: cmd, url: cmd === 'nav' ? positionals[1] : undefined, before: was, after: st.focused, changed, closed, leftover, settled: st.settled, settledMs: st.settledMs,
                     ...(sheet && sheet.dismissible && !o.force ? { how: 'pulled the sheet down', sheet: { presentation: sheet.presentation, presentationOf: 'UIKit' } } : {}) };
    if (!st.settled) process.exitCode = 1;
    else if (isBack && !changed && !closed) process.exitCode = 1;
    if (o.json) return console.log(JSON.stringify({ device: dev, ok: true, result }, null, 2));
    const { c } = format;
    const how = st.settled ? `settled in ${st.settledMs} ms` : c.red(`not settled after ${st.settledMs} ms (still moving)`);
    let line = `${dev} · ${cmd}${result.url ? ` ${result.url}` : ''} · ${how} · ${settleNav.routeText(was)} → ${c.bold(settleNav.routeText(st.focused))}`;
    if (closed) line += ` (the route stayed; closed: ${closed.slice(0, 6).join(', ')}${closed.length > 6 ? ` and ${closed.length - 6} more` : ''})`;
    else if (!changed) line += c.yellow(isBack ? (sheet ? ` (the ${sheet.presentation} sheet was pulled down but did not close)` : ((before.result && before.result.navigators) || []).some((n) => n.index > 0) ? ' (nothing went back: something else took the back gesture, or the screen disabled it)' : ' (nothing went back: the first screen)') : ' (the route did not change)');
    else if (sheet) line += c.dim(' (pulled the sheet down)');
    if (leftover) line += '\n' + c.yellow(`  still shown over ${settleNav.routeText(st.focused)}: ${leftover} (left over from ${settleNav.routeText(was)})`);
    return console.log(line);
  }

  if (cmd === 'tap' || cmd === 'scroll') {
    let rtlScroll = false;
    const testID = positionals[1] || o.testID;
    if (!testID) throw new Error(`Usage: uitq ${cmd} <testID>`);
    const params = { testID };
    if (o.index !== undefined) params.index = wholeNumber(o.index, '--index');
    if (cmd === 'scroll') {
      if (o.to !== undefined) {
        if (o.to !== 'end' && o.to !== 'start') throw new Error('--to must be "end" or "start"');
        params.to = o.to;
      }
      for (const k of ['x', 'y', 'dx', 'dy']) {
        if (o[k] === undefined) continue;
        if (!/^-?\d*\.?\d+$/.test(o[k])) throw new Error(`--${k} must be a number`);
      }
      if (o.x !== undefined) params.x = Number(o.x);
      if (o.y !== undefined) params.y = Number(o.y);
      // --dx / --dy scroll by an amount from where the view is now (negative = back).
      if (o.dx !== undefined || o.dy !== undefined) {
        if (o.x !== undefined || o.y !== undefined || o.to !== undefined) throw new Error('--dx/--dy cannot be combined with --x, --y or --to');
        const m = await query({ port, device, cmd: 'measure', params: { visibleOnly: false, match: { testID } }, waitMs: Number(o.wait) * 1000 });
        const j = ((m.result && m.result.joined) || []).find((e) => e.native && e.native.scroll);
        if (!j) throw new Error(`No scroll view with testID "${testID}"`);
        const off = j.native.contentOffset || { x: 0, y: 0 };
        params.x = off.x + Number(o.dx || 0);
        params.y = off.y + Number(o.dy || 0);
      }
      if (o.animated) params.animated = true;
      // A horizontal scroll view laid out right to left starts at its right edge; React Native's
      // scrollTo(0) / scrollToEnd are physical there (and differ by platform): --to follows the reading
      // direction, so they swap.
      if (params.to) {
        const m = await query({ port, device, cmd: 'measure', params: { visibleOnly: false, match: { testID } }, waitMs: Number(o.wait) * 1000 });
        const j = ((m.result && m.result.joined) || []).find((e) => e.native && e.native.scroll);
        const cs = j && j.native.contentSize, fr = j && j.native.frame;
        if (j && j.rtl && cs && fr && cs.w > fr.w + 1 && cs.h <= fr.h + 1) {
          rtlScroll = true;
          params.to = params.to === 'end' ? 'start' : 'end';
        }
      }
    }
    const settle = wholeNumber(o.settle, '--settle');
    // A tap while a screen is still sliding in reads a half-mounted screen: wait for it first.
    if (cmd === 'tap') {
      const sc = await query({ port, device, cmd: 'screens', params: {}, waitMs: 5000 }).catch(() => null);
      if (sc && ((sc.result && sc.result.screens) || []).some((x) => x.animating)) await waitSettled(sc.device || device, 2000);
    }
    // Read before acting: reads right after the tap would land in the middle of the animation it
    // starts, taking the UI thread and causing the very stalls a trace is recording.
    let warning = '';
    // Where a finger would tap, when it reaches this element: tap then touches there natively, as a
    // person does (hit testing, Pressability, gesture handlers). Otherwise (--force, or a finger would
    // reach something else) it calls onPress directly.
    let touch = null;
    if (cmd === 'tap') {
      // An element a user cannot tap now (scrolled away, hidden, under the keyboard or another view)
      // is refused unless --force; one whose middle a finger would not reach gets a warning.
      let m = await query({ port, device, cmd: 'measure', params: { visibleOnly: false, match: { testID } }, waitMs: 5000 });
      if (!((m.result && m.result.joined) || []).some((e) => e.testID === testID)) {
        await new Promise((r) => setTimeout(r, 500));
        m = await query({ port, device, cmd: 'measure', params: { visibleOnly: false, match: { testID } }, waitMs: 5000 });
      }
      let chosen = chooseCopy(m.result && m.result.joined, testID, params.index);
      for (let i = 0; chosen.node && ((chosen.node.status === 'hidden' && i < 1) || (chosen.node.status === 'not-mounted' && i < 3)); i++) {
        await new Promise((r) => setTimeout(r, 150));
        m = await query({ port, device, cmd: 'measure', params: { visibleOnly: false, match: { testID } }, waitMs: 5000 });
        chosen = chooseCopy(m.result && m.result.joined, testID, params.index);
      }
      const j = chosen.node;
      if (chosen.note) process.stderr.write(format.c.dim(chosen.note) + '\n');
      // The action fires exactly the copy that was checked (by its native tag), whatever order the
      // action script finds copies in.
      if (typeof j.tag === 'number') {
        params.tag = j.tag;
        delete params.index;
      }
      const unreachable = { offscreen: 'scrolled away or off screen', hidden: 'hidden', keyboard: 'under the keyboard', covered: 'under another view',
                            'zero-size': 'no area on screen: scaled to 0, 0 wide or high, or turned edge-on',
                            'not-mounted': 'not on screen', flattened: 'not drawn as a view of its own',
                            detached: 'on a screen that is not shown: an inactive tab, or under another screen; navigate there first' };
      // A run of nested Text is drawn by its paragraph: a finger on the run reaches it.
      const run = textRun(j);
      const reason = !j ? 'not found' : unreachable[j.status] && !run ? `${j.status} (${unreachable[j.status]})` : null;
      if (reason && !o.force) {
        const advice = reachAdvice(j.status);
        throw refusal(`${testID} is ${reason}: a user cannot tap it now, so tap refuses to call its onPress. ${advice}, or add --force.`, { status: j.status });
      }
      if (reason) warning = `${testID} is ${reason}; onPress was called anyway (--force)`;
      // Android delivers touches to a transparent view: a finger there presses it, though nobody sees it.
      if (j && j.status === 'invisible') warning = `${testID} is invisible (opacity 0): a user cannot see it, but a finger there presses it`;
      const r = (j && j.native && j.native.screenVisibleRect) || run;
      if (!reason && r && r.w > 0) {
        try {
          const l = await query({ port, device, cmd: 'layers', params: { at: { x: r.x + r.w / 2, y: r.y + r.h / 2 }, target: testID, ...(typeof j.tag === 'number' ? { targetTag: j.tag } : {}) }, waitMs: 5000 });
          const t = l.result && l.result.touch;
          const rec = t && t.receiver;
          // An element with its own handlers must get the touch itself; one without (a label inside a
          // Pressable) is fine when an ancestor gets it, as tap does too.
          // Its own handlers come with the measure read: no third read (touchmap) is needed.
          const ownHandlers = Array.isArray(j.handlers) && j.handlers.length > 0;
          const ok = rec && (rec.relation === 'self' || rec.relation === 'inside' || (!ownHandlers && rec.relation === 'ancestor'));
          // React Native's dev overlay (the LogBox toast) above it. On Android no touch in its container's
          // band reaches the app, though the container is box-none and wider than the toast drawn (a Pixel
          // 9 and an emulator, by adb input tap); on iOS only what takes touches itself does.
          const stack = (l.result && l.result.stack) || [];
          const own = stack.findIndex((v) => (typeof j.tag === 'number' && v.tag === j.tag) || (v.testID && v.testID === testID));
          const android = /^android/.test(String(l.device || ''));
          const overlay = stack.slice(0, own < 0 ? stack.length : own).find((v) => v.devOverlay && (v.takesTouch || android));
          if (overlay && !o.force) {
            // The toast itself takes the finger, or (Android) its wider, box-none container's band does.
            const why = overlay.takesTouch ? ': a finger at its middle would press it instead' : ', which takes touches there (its container is wider than the toast): a finger would not reach the app';
            throw refusal(`${testID} is under ${overlay.devOverlay}${why}, so tap refuses to call its onPress. Dismiss the toast, or add --force.`, { status: 'covered', by: overlay });
          }
          // Drawn over by something else (a sheet's backdrop, a scrim, a toast): a finger would press
          // that instead, so calling this onPress is something a user cannot do.
          if (t && t.hit && t.hit.relation === 'unrelated' && !o.force) {
            throw refusal(`${testID} is under ${layersFmt.who(t.hit)}: a finger at its middle would ${rec ? `press ${layersFmt.who(rec)}` : 'land on it'} instead, so tap refuses to call its onPress. Close what covers it, or add --force.`, { status: 'covered', by: t.hit });
          }
          if (t && !ok) {
            warning = `A real finger at its middle would reach ${rec ? `${layersFmt.who(rec)} (${rec.decidedIn})` : `${layersFmt.who(t.hit)}, which has no handlers`}, not this onPress, so onPress was called directly. Use \`uitq press ${testID}\` to touch it like a user.`;
          }
          // Nothing of its own takes the touch, only a scroll view around it: a finger there scrolls, no
          // onPress runs (the direct call would find none either).
          if (rec && /ScrollView/.test(String(rec.type || '')) && !ownHandlers && rec.relation === 'ancestor' && !o.force) {
            throw refusal(`"${testID}" and its ancestors have no onPress handler: a finger there only reaches ${layersFmt.who(rec)}, which scrolls. Nothing to tap.`, { status: 'no-handler', receiver: rec });
          }
          // A disabled element takes the touch and does nothing (as the direct call refuses).
          if (rec && rec.disabled && (rec.relation === 'self' || rec.relation === 'inside') && !o.force) {
            throw refusal(`"${testID}" is disabled: a tap does nothing. Add --force to call its onPress anyway.`, { status: 'disabled' });
          }
          if (t && t.keyboardDismiss && !o.force && !o.direct) {
            // A person's first tap here only closes the keyboard: say so instead of claiming onPress ran.
            throw refusal(`The keyboard is up and ${layersFmt.who(t.keyboardDismiss)} (keyboardShouldPersistTaps "never") takes the first tap to dismiss it: a finger on ${testID} would only close the keyboard. Run uitq blur first, or add --direct to call its onPress.`, { status: 'keyboard-dismiss', by: t.keyboardDismiss });
          }
          // A capture handler on the way may take the touch at run time: call onPress directly and say so.
          if (ok && t && (t.mayCapture || []).length && !o.direct && !o.force) {
            warning = [warning, `${t.mayCapture.map((x) => layersFmt.who(x)).join(', ')} may capture a touch here (onStartShouldSetResponderCapture), so onPress was called directly.`].filter(Boolean).join('\n');
          } else if (ok && !o.force && !o.direct) touch = { x: r.x + r.w / 2, y: r.y + r.h / 2, receiver: rec.relation === 'self' ? testID : layersFmt.who(rec), app: m.app };
        } catch (e) {
          if (e instanceof Incomplete || e.refused) throw e;
          warning = `could not check where a finger would land: ${e.message}`;
        }
      }
    }
    let res;
    if (touch) {
      // A quick tap: down, lifted natively 90 ms later, wherever the reads in between take.
      const t0 = Date.now();
      const waitMs = Number(o.wait) * 1000;
      const down = await query({ port, device, cmd: 'touch', params: { phase: 'down', x: touch.x, y: touch.y, label: `tap ${testID}`.slice(0, 200), liftAfterMs: 90, liftPhase: 'up' }, waitMs });
      const up = down.result && down.result.ok === true ? await query({ port, device: down.device || device, cmd: 'touch', params: { phase: 'await' }, waitMs }) : down;
      const failed = !(up.result && up.result.ok === true);
      res = { ...down, ms: Date.now() - t0, result: failed
        ? { ok: false, action: 'tap', testID, via: 'touch', error: (up.result && up.result.error) || 'the touch failed' }
        : { ok: true, action: 'tap', testID, via: 'touch', at: { x: touch.x, y: touch.y }, receiver: touch.receiver } };
      if (!res.app) res.app = touch.app;
    } else {
      res = await query({ port, device, cmd, params, waitMs: Number(o.wait) * 1000 });
    }
    if (warning) res.warning = warning;
    if (o.json) return console.log(JSON.stringify(res, null, 2));
    if (res.ok === false) throw new Error(res.error || 'The app returned an error');
    if (!res.result || res.result.ok !== true) throw new Error((res.result && res.result.error) || `${cmd} failed`);
    if (settle) await new Promise((r) => setTimeout(r, Math.min(settle, 10000)));
    let position;
    if (cmd === 'scroll') {
      // Read back where the ScrollView really is: requests past the content are clamped by the platform.
      const readBack = async () => {
        const m = await query({ port, device: res.device, cmd: 'measure', params: { visibleOnly: false, match: { testID } }, waitMs: Number(o.wait) * 1000 });
        const j = m.result && Array.isArray(m.result.joined) ? m.result.joined.find((e) => e.native && e.native.scroll) : null;
        if (!j) return undefined;
        const n = j.native;
        const f = n.frame || {};
        const size = n.contentSize || {};
        const offset = n.contentOffset || { x: 0, y: 0 };
        // The maximum from sizes rounded to 0.1 can sit a hair under the offset the platform reached.
        const max = { x: Math.max(0, (size.w || 0) - (f.w || 0)), y: Math.max(0, (size.h || 0) - (f.h || 0)) };
        for (const k of ['x', 'y']) if (offset[k] > max[k] && offset[k] - max[k] < 0.5) max[k] = offset[k];
        return { offset, max, requested: params.to ? undefined : { x: params.x, y: params.y } };
      };
      const short = (p) => p && (p.offset.y < p.max.y - 1 || p.offset.x < p.max.x - 1);
      // An animated scroll is still moving when the command returns: read until it stops (up to 2 s).
      const readSettled = async () => {
        let p = await readBack();
        for (let i = 0; i < 20 && params.animated && short(p); i++) {
          await new Promise((r) => setTimeout(r, 100));
          const next = await readBack();
          const still = next && Math.abs(next.offset.x - p.offset.x) < 0.5 && Math.abs(next.offset.y - p.offset.y) < 0.5;
          p = next;
          if (still) break;
        }
        return p;
      };
      position = await readSettled();
      // --to end while the content was still growing (a list rendering more rows): go again once,
      // as the same interaction (not marked again in a perf recording).
      if (params.to === 'end' && !rtlScroll && short(position)) {
        const send = (p) => query({ port, device: res.device, cmd, params: p, waitMs: Number(o.wait) * 1000 });
        // A server older than this CLI (not restarted since the upgrade) refuses "again": sent as before.
        await send({ ...params, again: true }).catch((e) => (/Unknown scroll field "again"/.test(e.message) ? send(params) : Promise.reject(e)));
        if (settle) await new Promise((r) => setTimeout(r, Math.min(settle, 10000)));
        position = await readSettled();
        if (short(position)) {
          warning = [warning, `stopped short of the end (${Math.round(position.offset.y * 10) / 10} of ${Math.round(position.max.y * 10) / 10}): the content may still be loading`].filter(Boolean).join('\n');
        }
      }
    }
    // --settled: wait for the navigation the tap started, and say where it ended.
    let nav = '';
    if (o.settled && cmd === 'tap') {
      const st = await waitSettled(res.device, o.within !== undefined ? wholeNumber(o.within, '--within') : 5000);
      nav = `\n${st.settled ? `settled in ${st.settledMs} ms` : format.c.red(`not settled after ${st.settledMs} ms`)} · ${settleNav.routeText(st.focused)}`;
      if (!st.settled) process.exitCode = 1;
    }
    const rtlNote = rtlScroll ? format.c.dim(` (right to left: --to ${o.to} follows the reading direction; offsets are physical)`) : '';
    return console.log(format.action(res, position) + rtlNote + (warning ? format.c.yellow(`\n${warning}`) : '') + nav);
  }

  if (cmd === 'focus' || cmd === 'type' || cmd === 'blur') {
    const testID = positionals[1] || o.testID;
    if (!testID && cmd !== 'blur') throw new Error(cmd === 'type' ? 'Usage: uitq type <testID> "text" [--clear] [--submit]' : `Usage: uitq ${cmd} <testID>`);
    const params = {};
    if (testID) params.testID = testID;
    if (o.index !== undefined) params.index = wholeNumber(o.index, '--index');
    if (o['software-keyboard']) params.softwareKeyboard = true;
    if (cmd === 'type') {
      if (positionals[2] === undefined && !o.clear) throw new Error('Usage: uitq type <testID> "text" [--clear] [--submit]');
      params.text = positionals[2] ?? '';
      if (o.clear) params.clear = true;
      if (o.submit) params.submit = true;
    }
    // Keyboards animate in and out, and the app may scroll the field into view after them. The result
    // is read once the keyboard rect and the field's frame stop changing (up to --settle ms, default 3000).
    const settle = process.argv.some((a) => a === '--settle' || a.startsWith('--settle=')) ? wholeNumber(o.settle, '--settle') : 3000;
    // Like a person: type, let the app re-render, then press return. Pressing return in the same native
    // turn would let onSubmitEditing see state from before the typed text.
    const submitLater = cmd === 'type' && params.submit && (params.text || params.clear);
    if (submitLater) delete params.submit;
    let res = await query({ port, device, cmd, params, waitMs: Number(o.wait) * 1000 });
    if (submitLater && res.result && res.result.ok === true) {
      await new Promise((r) => setTimeout(r, 300));
      res = await query({ port, device: res.device, cmd, params: { testID, ...(params.index !== undefined ? { index: params.index } : {}), text: '', submit: true }, waitMs: Number(o.wait) * 1000 });
    }
    if (o.json && !settle) return console.log(JSON.stringify(res, null, 2));
    if (res.ok === false) throw new Error(res.error || 'The app returned an error');
    if (!res.result || res.result.ok !== true) throw new Error((res.result && res.result.error) || `${cmd} failed`);
    const read = async () => {
      const f = await query({ port, device: res.device, cmd: 'fits', params: { visibleOnly: false, ...(testID ? { match: { testID } } : {}) }, waitMs: Number(o.wait) * 1000 });
      const n = testID && f.result && Array.isArray(f.result.nodes) ? f.result.nodes.find((x) => x.input) || f.result.nodes[0] : null;
      return {
        keyboard: f.result ? f.result.keyboard : undefined,
        input: n && n.input,
        issue: n && Array.isArray(n.issues) ? n.issues.find((i) => i.kind === 'under-keyboard') : undefined,
        // What has to stop moving: the keyboard and the field's on-screen frame. Compared as numbers in a
        // fixed order (iOS serializes object keys in no particular order).
        key: (() => {
          const kb = (f.result && f.result.keyboard) || {};
          const fr = (n && (n.screenFrame || n.frame)) || {};
          return [kb.x, kb.y, kb.w, kb.h, fr.x, fr.y, fr.w, fr.h].map((v) => (typeof v === 'number' ? Math.round(v * 10) / 10 : null)).join(',') +
            `|${!!(n && n.input && n.input.focused)}`;
        })(),
      };
    };
    let after;
    let settledMs;
    if (settle) {
      // Poll every 100 ms; settled after 3 identical reads (200 ms without movement), never before 300 ms.
      const start = Date.now();
      const limit = Math.min(settle, 10000);
      let last = null;
      let same = 0;
      await new Promise((r) => setTimeout(r, Math.min(300, limit)));
      for (;;) {
        after = await read();
        same = last !== null && after.key === last ? same + 1 : 0;
        last = after.key;
        if (same >= 2) { settledMs = Date.now() - start; break; }
        if (Date.now() - start >= limit) break;
        await new Promise((r) => setTimeout(r, 100));
      }
      if (settledMs === undefined) after.unsettled = limit;
      else after.settledMs = settledMs;
    } else if (testID) {
      after = await read();
    }
    if (after) delete after.key;
    if (!testID && after) {
      delete after.input;
      delete after.issue;
    }
    if (o.json) return console.log(JSON.stringify({ ...res, after }, null, 2));
    return console.log(format.action(res, after));
  }

  if (cmd === 'compare') {
    if (!positionals[1]) throw new Error('Usage: uitq compare <reference.json>');
    let data;
    try {
      data = JSON.parse(fs.readFileSync(positionals[1], 'utf8'));
    } catch (e) {
      throw new Error(`Cannot read ${positionals[1]}: ${e.message}`);
    }
    if (o.styles) {
      if (!data || typeof data.styles !== 'object' || !data.styles) throw new Error(`${positionals[1]} has no "styles"; regenerate it with styles`);
      if (!/^\d*\.?\d+$/.test(o['color-tolerance'])) throw new Error('--color-tolerance must be a number');
      const skip = (o.ignore || []).flatMap((s) => s.split(',')).map((s) => s.trim()).filter(Boolean).map(glob);
      const res = await query({ port, device, cmd: 'styles', params: { visibleOnly: false }, waitMs: Number(o.wait) * 1000 });
      if (res.ok === false) throw new Error(res.error || 'The app returned an error');
      const rows = compareStyles(data.styles, res.result && res.result.nodes, { colorTolerance: Number(o['color-tolerance']), only: (id) => !skip.some((re) => re.test(id)) });
      if (o.json) console.log(JSON.stringify({ device: res.device, rows }, null, 2));
      else console.log(format.compareStyles(res, rows, { all: o.verbose }));
      if (rows.some((r) => r.status !== 'ok')) process.exitCode = 1;
      return;
    }
    const reference = parseReference(data);
    if (!/^\d*\.?\d+$/.test(o.tolerance)) throw new Error('--tolerance must be a number');
    if (!/^[xywh]+$/.test(o.check)) throw new Error('--check takes any of the letters x, y, w, h');
    const res = await query({ port, device, cmd: 'measure', params: { visibleOnly: false }, waitMs: Number(o.wait) * 1000 });
    if (res.ok === false) throw new Error(res.error || 'The app returned an error');
    if (o.anchor !== 'left' && o.anchor !== 'any') throw new Error('--anchor must be "left" or "any"');
    let refScreen = referenceScreen(data);
    if (o['ref-width'] !== undefined) {
      if (!/^\d*\.?\d+$/.test(o['ref-width'])) throw new Error('--ref-width must be a number');
      refScreen = { w: Number(o['ref-width']), h: refScreen ? refScreen.h : 0 };
    }
    const list = (v) => (v || []).flatMap((s) => s.split(',')).map((s) => s.trim()).filter(Boolean);
    const ignore = list(o.ignore);
    const ignoreWithin = list(o['ignore-within']);
    const report = compare(reference, appFrames(res.result), {
      tolerance: Number(o.tolerance), align: o.align, check: o.check, ignore, ignoreWithin, anchor: o.anchor, parents: referenceParents(data), refScreen, appScreen: res.result && res.result.screen,
    });
    if (o.json) console.log(JSON.stringify({ device: res.device, ...report }, null, 2));
    else console.log(format.compare(res, report, { all: o.verbose }));
    if (report.rows.some((r) => r.status !== 'ok' && r.status !== 'unmeasurable')) process.exitCode = 1;
    return;
  }

  if (cmd === 'pixel') {
    let x;
    let y;
    let node;
    if (o.testID) {
      const s = await query({ port, device, cmd: 'styles', params: { visibleOnly: false, match: { testID: o.testID } }, waitMs: Number(o.wait) * 1000 });
      node = s.result && Array.isArray(s.result.nodes) ? s.result.nodes.find((n) => n.screenFrame) : null;
      if (!node) throw new Error(`No element with testID "${o.testID}" and a native view`);
      if (node.status && node.status !== 'visible' && node.status !== 'clipped') {
        throw new Error(`"${o.testID}" is ${node.status}${node.status === 'offscreen' ? ' (scroll it into view first)' : node.status === 'keyboard' ? ' (behind the keyboard; run uitq blur)' : ''}, so the screen does not show it`);
      }
      // Inside the top-left corner of the part that is on screen, past the border and the corner arc:
      // usually the element's own background. The visible rect excludes what a scroll view clips.
      const f = node.screenVisibleRect && node.screenVisibleRect.w > 0 && node.screenVisibleRect.h > 0 ? node.screenVisibleRect : node.screenFrame;
      const st = flattenStyle(node.native);
      const inset = Math.max(st['borderWidths.left'] || 0, st['borderWidths.top'] || 0, (st['radii.topLeft'] || 0) * 0.3) + 2;
      x = f.x + Math.min(inset, f.w / 2);
      y = f.y + Math.min(inset, f.h / 2);
    } else {
      if (!/^-?\d*\.?\d+$/.test(positionals[1] || '') || !/^-?\d*\.?\d+$/.test(positionals[2] || '')) throw new Error('Usage: uitq pixel <x> <y>  or  uitq pixel --testID <id>');
      x = Number(positionals[1]);
      y = Number(positionals[2]);
    }
    const scale = 3;
    const res = await query({ port, device, cmd: 'screenshot', params: { scale, format: 'png' }, waitMs: Number(o.wait) * 1000 });
    const shot = res.result && res.result.screenshot;
    if (!shot || !shot.image) throw new Error((shot && shot.error) || 'The app returned no image');
    if (!(x >= 0 && y >= 0 && x < shot.w && y < shot.h)) {
      throw new Error(`${Math.round(x * 10) / 10},${Math.round(y * 10) / 10} is outside the ${shot.w}×${shot.h} screen`);
    }
    const img = decodePng(Buffer.from(shot.image, 'base64'));
    const color = pixelAt(img, x * (img.width / shot.w), y * (img.height / shot.h));
    const out = { device: res.device, x: Math.round(x * 10) / 10, y: Math.round(y * 10) / 10, color };
    if (node) {
      const bg = flattenStyle(node.native).backgroundColor;
      out.testID = o.testID;
      if (bg) {
        out.backgroundColor = bg;
        out.deltaE = Math.round(deltaE(bg, color) * 100) / 100;
      }
    }
    if (o.json) return console.log(JSON.stringify(out, null, 2));
    let why = '';
    if (node && out.deltaE > 2.3) {
      // Name the rendered reasons the screen differs from the element's own background.
      const st = flattenStyle(node.native);
      const reasons = [];
      if (typeof st.effectiveOpacity === 'number' && st.effectiveOpacity < 1) reasons.push(`opacity ${st.effectiveOpacity} mixes it with what is behind`);
      if (st.blendMode) reasons.push(`blend mode ${st.blendMode}`);
      if (st['effect.kind']) reasons.push(`${st['effect.kind']} effect`);
      if (st.gradient || st['gradient.colors']) reasons.push('gradient');
      why = format.c.yellow(` (${reasons.length ? reasons.join('; ') : 'something is drawn over it'})`);
      out.reasons = reasons;
    }
    const vs = out.backgroundColor ? ` · native backgroundColor ${format.value(out.backgroundColor)} · ΔE ${out.deltaE}${why}` : '';
    return console.log(`${res.device} · ${format.value(color)} at ${out.x},${out.y}${node ? ` in ${o.testID}` : ''}${vs}`);
  }

  if (cmd === 'align') {
    const target = positionals[1] || o.testID;
    if (!target) throw new Error('Usage: uitq align <parent testID> [--nodes a,b,c] [--axis x|y|both] [--expect left|center|right|top|bottom]');
    const params = { target, visibleOnly: false };
    if (o.nodes) params.nodes = o.nodes.split(',').map((s) => s.trim()).filter(Boolean);
    if (o.axis) {
      if (!['x', 'y', 'both'].includes(o.axis)) throw new Error('--axis must be x, y or both');
      params.axis = o.axis;
    }
    if (o.expect) {
      if (!['left', 'center', 'right', 'top', 'bottom', 'start', 'end'].includes(o.expect)) throw new Error('--expect must be left, center, right, top, bottom, start or end');
      params.expect = o.expect;
    }
    if (o.index != null) {
      if (!/^\d+$/.test(o.index)) throw new Error('--index must be a whole number');
      params.targetIndex = Number(o.index);
    }
    const res = await query({ port, device, cmd, params, waitMs: Number(o.wait) * 1000 });
    if (res.result) res.result.expected = params.expect || undefined;
    if (alignFmt.failed(res.result)) process.exitCode = 1;
    if (o.json) return console.log(JSON.stringify(res, null, 2));
    if (res.ok === false) throw new Error(res.error || 'The app returned an error');
    return console.log(alignFmt.format(res));
  }

  if (!QUERY_COMMANDS.includes(cmd)) throw new Error(`Unknown command "${cmd}". Run uitq --help`);
  const params = { visibleOnly: !o.all };
  if (o.wraps) params.wraps = true;
  if (o.diffs && cmd === 'styles') params.diffsOnly = true;
  const match = {};
  for (const k of ['testID', 'type', 'owner', 'text']) if (o[k]) match[k] = o[k];
  if (o.tag) {
    if (!/^\d+$/.test(o.tag)) throw new Error('--tag must be a whole number');
    match.tag = Number(o.tag);
  }
  if (Object.keys(match).length) params.match = match;
  // Asking for one exact test id means "that element", wherever it is: scrolled away, behind the
  // keyboard or hidden. Its status says which. Globs and unfiltered queries stay visible-only.
  if ((cmd === 'measure' || cmd === 'styles') && typeof match.testID === 'string' && !match.testID.includes('*')) params.visibleOnly = false;
  // --all: every element, also those scrolled away or off screen (styles, measure, fits, tree).
  if (o.all && ['styles', 'measure', 'fits', 'tree', 'squeezed'].includes(cmd)) params.visibleOnly = false;

  const res = await query({ port, device, cmd, params, waitMs: Number(o.wait) * 1000 });
  let allowed = 0;
  if (o.allow && (cmd === 'fits' || cmd === 'squeezed') && res.result && Array.isArray(res.result.nodes)) {
    ({ kept: res.result.nodes, allowed } = allowNodes(res.result.nodes, o.allow));
    if (cmd === 'squeezed' && res.result.nodes.length) process.exitCode = 1;
  }
  // squeezed is a checker: any finding left (after --allow) exits 1, with or without --allow.
  if (cmd === 'squeezed' && res.result && Array.isArray(res.result.nodes) && res.result.nodes.length) process.exitCode = 1;
  if (o.json) return console.log(JSON.stringify(allowed ? { ...res, allowed } : res, null, 2));
  if (res.ok === false) throw new Error(res.error || 'The app returned an error');
  // A filter that matched nothing: why, before any verdict ("every node fits" would be about no node).
  let hint = null;
  if (params.match && cmd !== 'ping') {
    const list = res.result && (res.result.joined || res.result.nodes || res.result.testIDs || res.result.react);
    if (Array.isArray(list) && !list.length && !allowed) hint = await emptyHint({ port, device: res.device, cmd, params });
  }
  if (hint && hint.noDiffs) {
    console.log(`${format.c.dim(`${res.device} · ${res.app || ''}`)}\n${format.c.green(`No differences: declared and rendered styles agree for ${hint.noDiffs} element${hint.noDiffs === 1 ? '' : 's'}.`)}`);
    return;
  }
  if (hint && hint.startsWith('No matches')) {
    // Nothing with that test id exists at all: nothing could be judged, as tap and press say.
    console.log(`${format.c.dim(`${res.device} · ${res.app || ''}`)}\n${format.c.yellow(hint)}`);
    process.exitCode = 2;
    return;
  }
  console.log(cmd === 'testids' ? format.testids(res, { plain: o.plain }) : cmd === 'styles' ? format.styles(res, { diffsOnly: o.diffs }) : format[cmd](res));
  if (allowed) console.log(format.c.dim(`${allowed} allowed by --allow`));
  if (hint) console.log(format.c.yellow(hint));
}

/** Why a filtered query came back empty: an unsupported pattern, or matches that are off screen. */
async function emptyHint({ port, device, cmd, params }) {
  const t = params.match.testID;
  // styles --diffs lists only elements whose styles differ: none listed, but the element exists.
  if (params.diffsOnly) {
    try {
      const all = await query({ port, device, cmd: 'measure', params: { match: params.match, visibleOnly: false }, waitMs: 5000 });
      const n = ((all.result && all.result.joined) || []).length;
      if (n) return { noDiffs: n };
    } catch {}
  }
  if (typeof t === 'string' && /[[\]{}]/.test(t)) return `No matches. --testID supports * (any run) and ? (one character), not [ ] { }.`;
  if (params.visibleOnly === false) return 'No matches, including hidden and off-screen nodes.';
  try {
    const all = await query({ port, device, cmd: 'measure', params: { ...params, visibleOnly: false }, waitMs: 5000 });
    const found = (all.result && all.result.joined) || [];
    // Matches on screen: the list is empty because none of them has a problem (squeezed).
    if (found.some((j) => ['visible', 'clipped', 'covered'].includes(j.status))) return null;
    if (found.length) {
      const by = {};
      for (const j of found) by[j.status] = (by[j.status] || 0) + 1;
      return `No visible matches; ${Object.entries(by).map(([s, n]) => `${n} ${s}`).join(', ')}. Add --all to include them.`;
    }
  } catch {}
  return 'No matches, including hidden and off-screen nodes.';
}

function wholeNumber(v, flag) {
  if (!/^\d+$/.test(v)) throw new Error(`${flag} must be a whole number`);
  return Number(v);
}

async function serve({ port, host, open }) {
  const { c } = format;
  const server = createServer({ port, host, log: (line) => console.log(`${c.dim(new Date().toLocaleTimeString())} ${line}`) });
  try {
    await server.listen();
  } catch (e) {
    if (e.code === 'EADDRINUSE') throw new Error(`Port ${port} is already in use. Is another uitq serve running?`);
    throw e;
  }
  const local = `http://localhost:${port}`;
  console.log(`${c.bold('uitq')} ${version}
  Web UI        ${c.cyan(local)}
  API           ${local}/api/<command>?device=<key>
  Apps connect  ws://localhost:${port} (iOS simulator)  ws://10.0.2.2:${port} (Android emulator)${host === '127.0.0.1' ? c.dim(`\n                Android over USB: adb reverse tcp:${port} tcp:${port} and the module url ws://localhost:${port} (uitq run does both)\n                Other physical devices: --host 0.0.0.0 and the module url set to this machine`) : ''}
`);
  if (open) {
    const opener = process.platform === 'darwin' ? 'open' : process.platform === 'win32' ? 'start' : 'xdg-open';
    spawn(opener, [local], { stdio: 'ignore', detached: true, shell: process.platform === 'win32' }).unref();
  }
  const stop = async () => {
    await server.close();
    process.exit(0);
  };
  process.on('SIGINT', stop);
  process.on('SIGTERM', stop);
}

process.stdout.on('error', (e) => {
  if (e.code === 'EPIPE') process.exit(0);
});

main().catch((e) => {
  if (jsonOutput && e.refused) {
    console.log(JSON.stringify({ ok: false, refused: true, command: userCommand, reason: e.message, ...e.details }, null, 2));
    process.exit(1);
  }
  console.error(format.c.red(e.message));
  // 0 clean, 1 findings or a refusal, 2 when nothing could be judged: no server, no or several
  // devices, a disconnect, no answer, an incomplete read, an element that does not exist.
  const couldNotJudge = e instanceof Incomplete || e.notJudged || (e.constructor && e.constructor.name === 'NoServer') || [404, 409, 503, 504].includes(e.status) ||
    /disconnected before answering|did not answer|No matching app connected within/.test(e.message);
  process.exit(couldNotJudge ? 2 : 1);
});
