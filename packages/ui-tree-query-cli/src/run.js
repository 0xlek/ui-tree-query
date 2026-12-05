'use strict';

// `uitq run ios|android`: builds and launches a debug build of an Expo project with uitq inside,
// without touching the project. Everything happens in a shadow project under
// ~/.uitq/run/<project-hash>/:
//   - every entry of the project is a symlink to the real one (sources, assets, tsconfig, ...),
//   - package.json, the app config, babel.config.js and metro.config.js are small generated wrappers
//     around the project's own that add the module, its config plugin and its babel plugin,
//   - node_modules links every package of the project's and holds a copy of the module and uitq-noop
//     (copies: their own requires must resolve through the project's packages),
//   - ios/ and android/ are generated there (continuous native generation) or copied from the
//     project when it commits them (a bare project).
// Metro runs in the shadow with the real project as a watch folder: edits reach the app (Fast
// Refresh) and a normal `expo run` or release build of the project has no uitq in it.

const crypto = require('crypto');
const fs = require('fs');
const os = require('os');
const path = require('path');
const { spawn, execFile, execFileSync } = require('child_process');

const OWN = new Set(['node_modules', 'ios', 'android', '.expo', '.git', 'package.json', 'app.json', 'app.config.js', 'app.config.ts',
  'app.config.json', 'app.config.cjs', 'app.config.mjs', 'babel.config.js', 'babel.config.cjs', '.babelrc', '.babelrc.js',
  'metro.config.js', 'metro.config.cjs']);
const MODULES = ['@0xlek/ui-tree-query', '@0xlek/uitq-noop'];

function home() {
  return process.env.UITQ_HOME || path.join(os.homedir(), '.uitq');
}

/** The Expo project at or above `dir`: the nearest package.json that depends on expo. */
function findProject(dir) {
  for (let d = path.resolve(dir); ; d = path.dirname(d)) {
    const pkg = path.join(d, 'package.json');
    if (fs.existsSync(pkg)) {
      const p = JSON.parse(fs.readFileSync(pkg, 'utf8'));
      if ((p.dependencies && p.dependencies.expo) || (p.devDependencies && p.devDependencies.expo)) return fs.realpathSync(d);
    }
    if (path.dirname(d) === d) throw new Error(`no Expo project at or above ${dir} (a package.json that depends on expo)`);
  }
}

function shadowOf(project) {
  return path.join(home(), 'run', crypto.createHash('sha1').update(project).digest('hex').slice(0, 12));
}

/** Where this CLI finds the module and uitq-noop: installed with it, or this repository's packages. */
function modulePath(name) {
  const repo = path.join(__dirname, '..', '..', name.split('/')[1]);
  if (fs.existsSync(path.join(repo, 'package.json'))) return repo;
  return path.dirname(require.resolve(`${name}/package.json`, { paths: [path.join(__dirname, '..')] }));
}

/** A symlink at `at` to `to`, replacing whatever is there unless it already points there. */
function link(to, at) {
  try {
    const st = fs.lstatSync(at);
    if (st.isSymbolicLink() && fs.readlinkSync(at) === to) return;
    fs.rmSync(at, { recursive: true, force: true });
  } catch {
    // nothing there yet
  }
  fs.symlinkSync(to, at);
}

const SKIP = new Set(['node_modules', 'build', '.cxx', '.gradle', 'Pods']);

/** A package's identity for copying: its version, path and every file's size and time (in this
 * repository the version stays the same while the sources change). */
function stampOf(from) {
  const version = JSON.parse(fs.readFileSync(path.join(from, 'package.json'), 'utf8')).version;
  const h = crypto.createHash('sha1');
  const walk = (d) => {
    for (const e of fs.readdirSync(d, { withFileTypes: true })) {
      if (SKIP.has(e.name)) continue;
      const p = path.join(d, e.name);
      if (e.isDirectory()) walk(p);
      else {
        const st = fs.statSync(p);
        h.update(`${p} ${st.size} ${st.mtimeMs}\n`);
      }
    }
  };
  walk(from);
  return `${version} ${from} ${h.digest('hex')}`;
}

/** Copies a package (not its node_modules or build output) when it changed. */
function copyPackage(from, to, tmp) {
  const want = stampOf(from);
  try {
    if (fs.readFileSync(path.join(to, '.uitq-copied'), 'utf8') === want && !process.env.UITQ_RUN_RECOPY) return;
  } catch {
    // not copied yet
  }
  // Copied outside node_modules (Metro watches it), then swapped in: another run's Metro never sees a half copy.
  fs.mkdirSync(tmp, { recursive: true });
  const fresh = path.join(tmp, `new-${process.pid}`);
  const old = path.join(tmp, `old-${process.pid}`);
  fs.rmSync(fresh, { recursive: true, force: true });
  fs.rmSync(old, { recursive: true, force: true });
  fs.cpSync(from, fresh, { recursive: true, filter: (src) => !SKIP.has(path.basename(src)) });
  fs.writeFileSync(path.join(fresh, '.uitq-copied'), want);
  if (fs.existsSync(to)) fs.renameSync(to, old);
  fs.renameSync(fresh, to);
  fs.rmSync(old, { recursive: true, force: true });
}

/** Whether `pid` is a live uitq process (a pid reused by something else is not). */
function liveUitq(pid) {
  try {
    process.kill(pid, 0);
  } catch (e) {
    if (e.code !== 'EPERM') return false;
  }
  try {
    // `uitq run …` or `node …/uitq.js run …`, options possibly before `run`.
    return /\buitq(\.js)?\s(.*\s)?run(\s|$)/.test(execFileSync('ps', ['-p', String(pid), '-o', 'command='], { encoding: 'utf8' }));
  } catch {
    return process.platform === 'win32';  // no ps: a live pid is taken as the run that wrote the claim
  }
}

/**
 * Registers this run on the shadow. Runs of one project (iOS and Android) share it; one that would copy
 * another module build (another CLI version, or this repository's sources since changed) would replace
 * it under the other's Metro and native build: refused. Left-overs of dead runs are cleared.
 */
const claims = new Set();  // this process's claim files, released on exit

function claimShadow(shadow, stamp) {
  const dir = path.join(shadow, '.uitq-sessions');
  const tmp = path.join(shadow, '.uitq-tmp');
  fs.mkdirSync(dir, { recursive: true });
  const mine = path.join(dir, String(process.pid));
  const version = require('../package.json').version;
  fs.writeFileSync(mine, JSON.stringify({ version, stamp }));
  const release = () => fs.rmSync(mine, { force: true });
  for (const f of fs.readdirSync(dir)) {
    const pid = Number(f);
    if (!Number.isInteger(pid) || pid === process.pid) continue;
    if (!liveUitq(pid)) {
      fs.rmSync(path.join(dir, f), { force: true });
      continue;
    }
    let theirs;
    try {
      theirs = JSON.parse(fs.readFileSync(path.join(dir, f), 'utf8'));
    } catch {
      continue;  // it ended meanwhile, or an older CLI's file
    }
    if (theirs.stamp !== stamp) {
      release();
      throw new Error(`another uitq run (process ${pid}, CLI ${theirs.version}) is using this project's build (${shadow}) with another module build than this one (CLI ${version}). Stop it first, or run both with the same CLI.`);
    }
  }
  if (fs.existsSync(tmp)) {
    for (const e of fs.readdirSync(tmp)) {
      const pid = Number(e.split('-').pop());
      if (pid !== process.pid && !liveUitq(pid)) fs.rmSync(path.join(tmp, e), { recursive: true, force: true });
    }
  }
  if (!claims.size) {
    process.on('exit', () => {
      for (const f of claims) fs.rmSync(f, { force: true });
    });
    // Ctrl+C ends `uitq run` (and its Metro): the claim goes with it.
    for (const sig of ['SIGINT', 'SIGTERM', 'SIGHUP']) {
      process.once(sig, () => process.exit(128 + (sig === 'SIGINT' ? 2 : sig === 'SIGTERM' ? 15 : 1)));
    }
  }
  claims.add(mine);
  return tmp;
}

/** Whether the project commits its own native folder (a bare project) rather than generating it. */
function committed(project, dir) {
  if (!fs.existsSync(path.join(project, dir))) return false;
  try {
    return execFileSync('git', ['-C', project, 'ls-files', '--', dir], { encoding: 'utf8' }).trim().length > 0;
  } catch {
    return true;  // not a git repository: treat it as the project's own
  }
}

function writeIfChanged(file, text) {
  try {
    if (fs.readFileSync(file, 'utf8') === text) return;
  } catch {
    // new
  }
  fs.rmSync(file, { force: true });
  fs.writeFileSync(file, text);
}

/** Builds or refreshes the shadow project; returns its path. */
function prepare(project, { iosUrl, androidUrl, label } = {}) {
  const shadow = shadowOf(project);
  fs.mkdirSync(shadow, { recursive: true });
  const tmp = claimShadow(shadow, MODULES.map((m) => stampOf(modulePath(m))).join('\n'));

  // The project's own entries, as links (stale links to entries since removed go too).
  const entries = new Set(fs.readdirSync(project).filter((e) => !OWN.has(e)));
  for (const e of entries) link(path.join(project, e), path.join(shadow, e));
  for (const e of fs.readdirSync(shadow)) {
    const at = path.join(shadow, e);
    if (!OWN.has(e) && !entries.has(e) && fs.lstatSync(at).isSymbolicLink()) fs.rmSync(at, { force: true });
  }

  // node_modules: the project's packages as links, the module and uitq-noop as copies.
  const nm = path.join(shadow, 'node_modules');
  if (fs.existsSync(nm) && fs.lstatSync(nm).isSymbolicLink()) fs.rmSync(nm);
  fs.mkdirSync(nm, { recursive: true });
  const pnm = path.join(project, 'node_modules');
  if (!fs.existsSync(pnm)) throw new Error(`${project} has no node_modules: install its dependencies first (npm install)`);
  const ours = new Set(MODULES);
  for (const e of fs.readdirSync(pnm)) {
    if (e.startsWith('@')) {
      fs.mkdirSync(path.join(nm, e), { recursive: true });
      for (const s of fs.readdirSync(path.join(pnm, e))) {
        if (!ours.has(`${e}/${s}`)) link(path.join(pnm, e, s), path.join(nm, e, s));
      }
    } else {
      link(path.join(pnm, e), path.join(nm, e));
    }
  }
  for (const name of MODULES) {
    fs.mkdirSync(path.join(nm, path.dirname(name)), { recursive: true });
    const at = path.join(nm, name);
    if (fs.existsSync(at) && fs.lstatSync(at).isSymbolicLink()) fs.rmSync(at);
    copyPackage(modulePath(name), at, tmp);
  }

  // package.json: the project's, depending on the module.
  const pkg = JSON.parse(fs.readFileSync(path.join(project, 'package.json'), 'utf8'));
  const moduleVersion = JSON.parse(fs.readFileSync(path.join(nm, MODULES[0], 'package.json'), 'utf8')).version;
  pkg.dependencies = { ...(pkg.dependencies || {}), [MODULES[0]]: moduleVersion };
  writeIfChanged(path.join(shadow, 'package.json'), JSON.stringify(pkg, null, 2) + '\n');

  // The app config: the project's, as Expo reads it, plus the module's config plugin.
  const options = {};
  if (iosUrl) options.iosUrl = iosUrl;
  if (androidUrl) options.androidUrl = androidUrl;
  if (label) options.label = label;
  writeIfChanged(path.join(shadow, 'app.config.js'), `// Generated by uitq run: ${project}'s config with the ui-tree-query config plugin.
const { getConfig } = require('@expo/config');
module.exports = () => {
  const { exp } = getConfig(${JSON.stringify(project)}, { skipSDKVersionRequirement: true, isPublicConfig: false });
  const plugins = (exp.plugins || []).filter((p) => (Array.isArray(p) ? p[0] : p) !== '@0xlek/ui-tree-query');
  // Prebuild needs an app id; a project that has none yet gets one here (the shadow only).
  const id = 'com.uitq.' + String(exp.slug || 'app').toLowerCase().replace(/[^a-z0-9]/g, '');
  const ios = { ...(exp.ios || {}), bundleIdentifier: (exp.ios && exp.ios.bundleIdentifier) || id };
  const android = { ...(exp.android || {}), package: (exp.android && exp.android.package) || id };
  return { ...exp, ios, android, plugins: [...plugins, ['@0xlek/ui-tree-query', ${JSON.stringify(options)}]] };
};
`);

  // babel: Metro runs in the project with the project's own babel config (the plugin is added by the
  // transformer wrapper below), so the shadow has none: a babel.config.js here would be looked for in the
  // project by Expo's CLI.
  const babelOwn = ['babel.config.js', 'babel.config.cjs'].map((f) => path.join(project, f)).find((f) => fs.existsSync(f));
  fs.rmSync(path.join(shadow, 'babel.config.js'), { force: true });

  // metro: the project's config (or Expo's default), rooted in the REAL project, so Expo Router's
  // require.context finds the routes (a symlinked directory in the shadow holds none for Metro) and edits
  // are the project's own files. The shadow is a watch folder for the module's copy, which resolves
  // through extraNodeModules; the babel plugin is added by a transformer wrapper (the project's babel
  // config is the one used) unless the project's config has it already.
  const metroOwn = ['metro.config.js', 'metro.config.cjs'].map((f) => path.join(project, f)).find((f) => fs.existsSync(f));
  const pluginPath = path.join(nm, MODULES[0], 'babel.js');
  const projectBabel = babelOwn ? fs.readFileSync(babelOwn, 'utf8') : '';
  const addPlugin = !projectBabel.includes('@0xlek/ui-tree-query/babel');
  writeIfChanged(path.join(shadow, 'metro.config.js'), `// Generated by uitq run: ${project}'s Metro config, rooted in the project, with the module from this shadow.
const fs = require('fs');
const path = require('path');
const project = ${JSON.stringify(project)};
const shadow = __dirname;
function adapt(config) {
  const transformer = { ...(config.transformer || {}) };
  ${addPlugin ? `const upstream = transformer.babelTransformerPath || require.resolve('@expo/metro-config/build/babel-transformer');
  const wrapper = path.join(shadow, '.uitq-babel-transformer.js');
  const text = '// Generated by uitq run: adds the ui-tree-query babel plugin.\\n' +
    'const up = require(' + JSON.stringify(upstream) + ');\\n' +
    'module.exports = { ...up, transform: (a) => up.transform({ ...a, plugins: [' + JSON.stringify(${JSON.stringify(pluginPath)}) + ', ...(a.plugins || [])] }) };\\n';
  try { if (fs.readFileSync(wrapper, 'utf8') !== text) fs.writeFileSync(wrapper, text); } catch { fs.writeFileSync(wrapper, text); }
  transformer.babelTransformerPath = wrapper;` : '// The project\'s babel config adds the plugin itself.'}
  const resolver = { ...(config.resolver || {}) };
  resolver.extraNodeModules = { ...(resolver.extraNodeModules || {}),
    '@0xlek/ui-tree-query': path.join(shadow, 'node_modules', '@0xlek', 'ui-tree-query'),
    '@0xlek/uitq-noop': path.join(shadow, 'node_modules', '@0xlek', 'uitq-noop') };
  // Only the module's copies: the rest of the shadow is build output (ios/, android/, generated files)
  // that another platform's build writes while this Metro runs, which would make it refresh the app.
  return { ...config, projectRoot: project, watchFolders: [...new Set([...(config.watchFolders || []), path.join(shadow, 'node_modules', '@0xlek')])], resolver, transformer };
}
${metroOwn ? `const own = require(${JSON.stringify(metroOwn)});
module.exports = typeof own === 'function' ? async (...a) => adapt(await own(...a)) : own && typeof own.then === 'function' ? own.then(adapt) : adapt(own);` : `module.exports = adapt(require('expo/metro-config').getDefaultConfig(project));`}
`);

  // Native folders: copied from a bare project; otherwise generated in the shadow by prebuild.
  for (const dir of ['ios', 'android']) {
    if (!committed(project, dir)) continue;
    const at = path.join(shadow, dir);
    if (!fs.existsSync(at)) fs.cpSync(path.join(project, dir), at, { recursive: true, filter: (s) => !['Pods', 'build', '.gradle', '.cxx'].includes(path.basename(s)) });
  }
  return shadow;
}

function exec(cmd, args, opts = {}) {
  return new Promise((resolve) => {
    const child = spawn(cmd, args, { stdio: 'inherit', ...opts });
    child.on('exit', (code) => resolve(code ?? 1));
  });
}

/** The booted simulator a target names (UDID or name), or the only booted one; null when none. */
function bootedSimulator(target) {
  let list;
  try {
    list = JSON.parse(execFileSync('xcrun', ['simctl', 'list', 'devices', 'booted', '-j'], { encoding: 'utf8' }));
  } catch {
    return null;
  }
  const booted = Object.values(list.devices || {}).flat().filter((d) => d.state === 'Booted');
  if (target) return booted.find((d) => d.udid === target || d.name === target) || null;
  return booted.length === 1 ? booted[0] : null;
}

async function waitForMetro(port, ms = 120000) {
  for (const until = Date.now() + ms; Date.now() < until; await new Promise((r) => setTimeout(r, 500))) {
    try {
      const res = await fetch(`http://localhost:${port}/status`);
      if ((await res.text()).includes('packager-status:running')) return true;
    } catch {
      // not up yet
    }
  }
  return false;
}

/**
 * Builds, installs and launches the app from the shadow project, then keeps Metro running there;
 * resolves with the exit code. On a booted iOS simulator it builds only, installs with simctl, starts
 * Metro and launches the app with simctl: expo run's own launch opens a deep link, which iOS holds
 * behind an "Open in ...?" prompt. Elsewhere (Android, iOS devices) it is `expo run`.
 */
/** The adb serial of a target (serial or AVD name), or the only device; null when ambiguous. */
function adbSerial(target) {
  let serials;
  try {
    serials = execFileSync('adb', ['devices'], { encoding: 'utf8' }).split('\n').slice(1).map((l) => l.split('\t')).filter((p) => p[1] === 'device').map((p) => p[0]);
  } catch {
    return null;
  }
  if (!target) return serials.length === 1 ? serials[0] : null;
  if (serials.includes(target)) return target;
  for (const s of serials) {
    try {
      if (execFileSync('adb', ['-s', s, 'emu', 'avd', 'name'], { encoding: 'utf8' }).split('\n')[0].trim() === target) return s;
    } catch {
      // a physical device: no avd name
    }
  }
  return null;
}

/** The shadow's app config as Expo reads it (the generated app.config.js). */
function shadowConfig(shadow) {
  return JSON.parse(execFileSync(process.execPath, ['-e', "process.stdout.write(JSON.stringify(require('./app.config.js')()))"], { cwd: shadow, encoding: 'utf8' }));
}

/**
 * Generates the platform's native folder in the shadow (prebuild), again whenever the config or the
 * module changed (a new server URL is written into the native project). A bare project's own folder,
 * copied by prepare, is left as it is.
 */
async function ensurePrebuild(expo, shadow, project, platform) {
  if (committed(project, platform)) return 0;
  const moduleVersion = JSON.parse(fs.readFileSync(path.join(shadow, 'node_modules', MODULES[0], 'package.json'), 'utf8')).version;
  const want = crypto.createHash('sha1').update(JSON.stringify(shadowConfig(shadow)) + moduleVersion).digest('hex');
  const stamp = path.join(shadow, `.uitq-prebuild-${platform}`);
  let have = null;
  try {
    have = fs.readFileSync(stamp, 'utf8');
  } catch {
    // never built
  }
  if (have === want && fs.existsSync(path.join(shadow, platform))) return 0;
  const code = await exec(expo, ['prebuild', '--platform', platform, '--clean'], { cwd: shadow, env: { ...process.env, CI: '1' } });
  if (code === 0) fs.writeFileSync(stamp, want);
  return code;
}

/** Whether something already listens on the port (another project's Metro, perhaps). */
function portInUse(port) {
  return new Promise((resolve) => {
    const s = require('net').connect({ port, host: '127.0.0.1' });
    s.once('connect', () => { s.destroy(); resolve(true); });
    s.once('error', () => resolve(false));
  });
}

async function startMetro(expo, shadow, port) {
  // Taken already: our Metro would not start, and the app would load whatever answers there.
  if (await portInUse(port)) throw new Error(`port ${port} is already in use (another Metro?): pick a free one with --metro-port`);
  const metro = spawn(expo, ['start', '--port', String(port)], { cwd: shadow, stdio: 'inherit' });
  const done = new Promise((resolve) => metro.on('exit', (code) => resolve(code ?? 0)));
  // Metro ends with this run: also when it is stopped by a signal sent to it alone, not the terminal's Ctrl+C.
  process.on('exit', () => metro.kill());
  if (!(await waitForMetro(port))) {
    metro.kill();
    throw new Error(`Metro did not start on port ${port}`);
  }
  return { done };  // wrapped: an async function returning the promise would wait for Metro to exit
}

async function launch(shadow, platform, { project, target, metroPort, serverPort = 8347, extra = [], buildOnly = false, abi } = {}) {
  const expo = path.join(shadow, 'node_modules', '.bin', 'expo');
  const port = metroPort || 8081;
  if (buildOnly) {
    // Android only: build the debug APK without a device (CI builds it before the emulator starts,
    // which then only installs it). The same --metro-port and --abi make the later install up to date.
    if (platform !== 'android') throw new Error('--build-only is for android');
    if (abi !== undefined && !/^[a-z0-9_-]+$/.test(abi)) throw new Error('--abi is an Android ABI such as x86_64 or arm64-v8a');
    const pre = await ensurePrebuild(expo, shadow, project, 'android');
    if (pre !== 0) return pre;
    const gradlew = path.join(shadow, 'android', process.platform === 'win32' ? 'gradlew.bat' : 'gradlew');
    const archArgs = abi ? [`-PreactNativeArchitectures=${abi}`] : [];
    const built = await exec(gradlew, ['app:assembleDebug', `-PreactNativeDevServerPort=${port}`, ...archArgs], { cwd: path.join(shadow, 'android') });
    if (built === 0) console.error(`uitq run: built ${path.join(shadow, 'android', 'app', 'build', 'outputs', 'apk', 'debug')}`);
    return built;
  }
  if (await portInUse(port)) throw new Error(`port ${port} is already in use (another Metro?): pick a free one with --metro-port`);
  if (platform === 'android') {
    // Android: the emulator or a USB device reaches Metro and the uitq server through adb reverse on
    // its own localhost (no local-network permission, unlike 10.0.2.2), and React Native is told the
    // Metro port through its debug_http_host preference.
    const serial = adbSerial(target);
    if (!serial) throw new Error(target ? `no adb device or emulator "${target}"` : 'several adb devices: pick one with --target <serial or AVD name>');
    const adb = (...a) => execFileSync('adb', ['-s', serial, ...a], { encoding: 'utf8' });
    const pre = await ensurePrebuild(expo, shadow, project, 'android');
    if (pre !== 0) return pre;
    // Built and installed by Gradle, not `expo run`: that would also launch the app, which then loads
    // its bundle from port 8081 (another project's Metro, perhaps).
    const gradlew = path.join(shadow, 'android', process.platform === 'win32' ? 'gradlew.bat' : 'gradlew');
    // Only the device's own ABI: a build of all four takes about three times as long.
    let abi = '';
    try {
      abi = adb('shell', 'getprop', 'ro.product.cpu.abi').trim();
    } catch {
      // all ABIs then
    }
    const archArgs = /^[a-z0-9_-]+$/.test(abi) ? [`-PreactNativeArchitectures=${abi}`] : [];
    const built = await exec(gradlew, ['app:installDebug', `-PreactNativeDevServerPort=${port}`, ...archArgs], { cwd: path.join(shadow, 'android'), env: { ...process.env, ANDROID_SERIAL: serial } });
    if (built !== 0) return built;
    const pkg = shadowConfig(shadow).android.package;
    // Android 17 asks for local-network access before any socket (even to localhost through adb
    // reverse); a socket opened before the answer hangs. The debug build this run just installed gets
    // it here, as a tester would grant it.
    try {
      adb('shell', 'pm', 'grant', pkg, 'android.permission.ACCESS_LOCAL_NETWORK');
    } catch {
      // an Android without the permission
    }
    adb('reverse', `tcp:${port}`, `tcp:${port}`);
    adb('reverse', `tcp:${serverPort}`, `tcp:${serverPort}`);
    adb('shell', 'am', 'force-stop', pkg);
    const prefs = `<?xml version='1.0' encoding='utf-8' standalone='yes' ?><map><string name="debug_http_host">localhost:${port}</string></map>`;
    execFileSync('adb', ['-s', serial, 'shell', `run-as ${pkg} sh -c 'mkdir -p shared_prefs && cat > shared_prefs/${pkg}_preferences.xml'`], { input: prefs });
    const { done } = await startMetro(expo, shadow, port);
    const activity = adb('shell', 'cmd', 'package', 'resolve-activity', '--brief', '-c', 'android.intent.category.LAUNCHER', pkg).trim().split('\n').pop();
    adb('shell', 'am', 'start', '-n', activity);
    console.error(`uitq run: launched ${pkg} on ${serial}; Metro on port ${port} (Ctrl+C stops it)`);
    // adb drops its reverse rules when a USB device reconnects: set again while Metro runs, so the app
    // keeps reaching Metro and the server.
    const keep = setInterval(() => {
      for (const p of [port, serverPort]) execFile('adb', ['-s', serial, 'reverse', `tcp:${p}`, `tcp:${p}`], () => {});
    }, 5000);
    return done.finally(() => clearInterval(keep));
  }
  const pre = await ensurePrebuild(expo, shadow, project, 'ios');
  if (pre !== 0) return pre;
  const sim = bootedSimulator(target);
  if (!sim) {
    // A device (or no booted simulator): expo run builds, installs and launches.
    const args = ['run:ios', ...(target ? ['--device', target] : []), '--port', String(port), ...extra];
    return exec(expo, args, { cwd: shadow });
  }
  const out = path.join(shadow, 'build', 'ios');
  fs.rmSync(out, { recursive: true, force: true });
  // The Metro port is baked in through RCT_METRO_PORT (Info.plist's RCTMetroPort), an Xcode build
  // setting taken from the environment (expo refuses --port with --no-bundler).
  const built = await exec(expo, ['run:ios', '--device', 'generic', '--no-bundler', '--output', out, ...extra], { cwd: shadow, env: { ...process.env, RCT_METRO_PORT: String(port) } });
  if (built !== 0) return built;
  const app = fs.readdirSync(out).find((f) => f.endsWith('.app'));
  if (!app) throw new Error(`the build produced no .app in ${out}`);
  const bundleId = execFileSync('/usr/libexec/PlistBuddy', ['-c', 'Print CFBundleIdentifier', path.join(out, app, 'Info.plist')], { encoding: 'utf8' }).trim();
  execFileSync('xcrun', ['simctl', 'install', sim.udid, path.join(out, app)]);
  const { done } = await startMetro(expo, shadow, port);
  try {
    execFileSync('xcrun', ['simctl', 'terminate', sim.udid, bundleId], { stdio: 'ignore' });
  } catch {
    // not running
  }
  execFileSync('xcrun', ['simctl', 'launch', sim.udid, bundleId], { stdio: 'ignore' });
  console.error(`uitq run: launched ${bundleId} on ${sim.name} (${sim.udid}); Metro on port ${port} (Ctrl+C stops it)`);
  return done;
}

module.exports = { findProject, shadowOf, prepare, launch, OWN };
