'use strict';

// The `uitq perf` analyzer: the same C++ rules the module is built with (PerfAnalyze.cpp, PerfWire.cpp),
// compiled on this machine into one small program the first time it is needed and cached under
// UITQ_HOME/bin by the hash of its sources. Input: a session's chunks, one per line; output: the report.

const crypto = require('crypto');
const fs = require('fs');
const os = require('os');
const path = require('path');
const { execFile, spawn } = require('child_process');

const SOURCES = ['Json.hpp', 'Json.cpp', 'Perf.hpp', 'PerfAnalyze.cpp', 'PerfWire.hpp', 'PerfWire.cpp', 'StartupAnalyze.hpp', 'StartupAnalyze.cpp', 'FramesAnalyze.hpp', 'FramesAnalyze.cpp'];

/**
 * Where the C++ sources are: the copy shipped with this CLI, so a CLI update alone brings its analyzer
 * fixes. The module next to it (this repository's, while developing) only when it is the same version:
 * in an app's node_modules that is the installed module, which may be older than the CLI.
 */
function sourceDir() {
  const own = path.join(__dirname, '..', 'native', 'src');
  const sibling = path.join(__dirname, '..', '..', 'ui-tree-query');
  const version = (dir) => {
    try {
      return JSON.parse(fs.readFileSync(path.join(dir, 'package.json'), 'utf8')).version;
    } catch {
      return null;
    }
  };
  const repo = path.join(sibling, 'cpp');
  const ownComplete = SOURCES.every((f) => fs.existsSync(path.join(own, f)));
  const sameVersion = version(sibling) && version(sibling) === version(path.join(__dirname, '..'));
  if (SOURCES.every((f) => fs.existsSync(path.join(repo, f))) && (sameVersion || !ownComplete)) return repo;
  return own;
}

function home() {
  return process.env.UITQ_HOME || path.join(os.homedir(), '.uitq');
}

let building = null;

/** The analyzer's path, compiling it when its sources changed. */
function ensure({ cxx = process.env.CXX || 'c++', binDir = process.env.UITQ_BIN || path.join(home(), 'bin') } = {}) {
  const dir = sourceDir();
  const main = path.join(__dirname, '..', 'native', 'analyze_main.cpp');
  const files = [...SOURCES.map((f) => path.join(dir, f)), main];
  const hash = crypto.createHash('sha256');
  for (const f of files) {
    if (!fs.existsSync(f)) return Promise.reject(new Error(`the perf analyzer's source ${f} is missing`));
    hash.update(fs.readFileSync(f));
  }
  const bin = path.join(binDir, `uitq-analyze-${hash.digest('hex').slice(0, 12)}`);
  if (fs.existsSync(bin)) return Promise.resolve(bin);
  if (building && building.bin === bin) return building.promise;
  const promise = new Promise((resolve, reject) => {
    fs.mkdirSync(binDir, { recursive: true });
    const tmp = `${bin}.${process.pid}.tmp`;
    const cpp = files.filter((f) => f.endsWith('.cpp'));
    execFile(cxx, ['-std=c++20', '-O2', `-I${dir}`, ...cpp, '-o', tmp], { timeout: 180000 }, (err, _out, stderr) => {
      building = null;
      if (err) {
        fs.rmSync(tmp, { force: true });
        const missing = err.code === 'ENOENT';
        return reject(new Error(missing
          ? `no C++ compiler (${cxx}) to build the perf analyzer: install the Xcode command line tools (xcode-select --install) or set CXX`
          : `building the perf analyzer failed: ${String(stderr).trim().split('\n').slice(-5).join('\n')}`));
      }
      fs.renameSync(tmp, bin);
      resolve(bin);
    });
  });
  building = { bin, promise };
  return promise;
}

/** Runs the analyzer over JSON lines (a perf session's chunks; with opts.args, startup runs): the report object. */
async function analyze(chunksText, opts = {}) {
  const bin = await ensure(opts);
  return new Promise((resolve, reject) => {
    const child = spawn(bin, (opts.args || []).map(String), { stdio: ['pipe', 'pipe', 'pipe'] });
    const out = [];
    const err = [];
    child.stdout.on('data', (d) => out.push(d));
    child.stderr.on('data', (d) => err.push(d));
    child.on('error', reject);
    child.on('close', (code) => {
      if (code !== 0) return reject(new Error(`the analyzer (uitq-analyze ${(opts.args || ['perf'])[0]}) failed (exit ${code}): ${Buffer.concat(err).toString().trim()}`));
      try {
        resolve(JSON.parse(Buffer.concat(out).toString()));
      } catch {
        reject(new Error(`the analyzer (uitq-analyze ${(opts.args || ['perf'])[0]}) printed no report`));
      }
    });
    child.stdin.on('error', () => {});
    child.stdin.end(chunksText);
  });
}

module.exports = { ensure, analyze, sourceDir, SOURCES };
