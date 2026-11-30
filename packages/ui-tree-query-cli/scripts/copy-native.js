'use strict';

// Copies the perf analyzer's C++ sources from the module into the CLI package before packing, so
// the published CLI can build the analyzer (src/analyzer.js) without the module's sources.
const fs = require('fs');
const path = require('path');
const { SOURCES } = require('../src/analyzer');

const from = path.join(__dirname, '..', '..', 'ui-tree-query', 'cpp');
const to = path.join(__dirname, '..', 'native', 'src');
fs.mkdirSync(to, { recursive: true });
for (const f of SOURCES) fs.copyFileSync(path.join(from, f), path.join(to, f));
console.log(`copied ${SOURCES.length} perf analyzer sources to native/src`);
