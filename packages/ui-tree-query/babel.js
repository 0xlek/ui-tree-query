'use strict';

// Babel plugin: in development, rewrites calls to Reanimated's `interpolate` and `interpolateColor`
// in app code to traced copies that record input, output, ranges and extrapolation into running
// trace recordings, labelled with the call site (file:line:column); files in node_modules are left
// untouched.
//
// In production bundles it points every import of @0xlek/ui-tree-query (in app code and in
// dependencies) at @0xlek/uitq-noop, which has the same API and does nothing, so tracing calls can
// stay in the code. Production means Metro's caller says isDev: false (expo export, release
// builds); without a caller, NODE_ENV or BABEL_ENV "production". `enabled: true|false` overrides.
// Add it before the presets' plugins run:
//
//   plugins: ['@0xlek/ui-tree-query/babel']

const path = require('path');

const TRACED = { interpolate: '__uitqInterpolate', interpolateColor: '__uitqInterpolateColor' };
const SOURCE = 'react-native-reanimated';
const TARGET = '@0xlek/ui-tree-query/js/reanimated';
const PACKAGE = '@0xlek/ui-tree-query';

// Module specifiers of the real package that app code can import, and their no-op stand-ins.
function noopFor(spec) {
  if (spec !== PACKAGE && !spec.startsWith(PACKAGE + '/')) return null;
  const sub = spec.slice(PACKAGE.length).replace(/\.js$/, '');
  const file = sub === '' || sub === '/js' || sub === '/js/index' ? 'index.js' : sub === '/js/reanimated' ? 'reanimated.js' : null;
  if (!file) return null;
  return require.resolve(`@0xlek/uitq-noop/js/${file}`, { paths: [__dirname] });
}

module.exports = function uitqTraceBabel(api, options = {}) {
  const t = api.types;
  const env = typeof api.env === 'function' ? api.env() : process.env.NODE_ENV;
  const callerDev = typeof api.caller === 'function' ? api.caller((c) => (c && typeof c.isDev === 'boolean' ? c.isDev : undefined)) : undefined;
  const production = callerDev !== undefined ? !callerDev : env === 'production' || process.env.NODE_ENV === 'production';
  const enabled = options.enabled !== undefined ? !!options.enabled : !production;
  if (!enabled) {
    const swap = (source) => {
      if (!source || !t.isStringLiteral(source.node)) return;
      const to = noopFor(source.node.value);
      if (to) source.replaceWith(t.stringLiteral(to));
    };
    return {
      name: 'uitq-noop',
      visitor: {
        ImportDeclaration: (p) => swap(p.get('source')),
        ExportNamedDeclaration: (p) => p.node.source && swap(p.get('source')),
        ExportAllDeclaration: (p) => swap(p.get('source')),
        CallExpression(p) {
          const callee = p.node.callee;
          const isRequire = t.isIdentifier(callee, { name: 'require' }) && !p.scope.hasBinding('require');
          if ((isRequire || t.isImport(callee)) && p.node.arguments.length >= 1) swap(p.get('arguments.0'));
        },
      },
    };
  }
  return {
    name: 'uitq-trace',
    visitor: {
      Program: {
        // Runs before the worklets plugin's visitors, so worklets capture the traced functions.
        enter(program, state) {
          if (!enabled) return;
          const filename = state.filename || state.file.opts.filename || '';
          if (/[\\/]node_modules[\\/]/.test(filename)) return;
          const root = state.file.opts.root || state.cwd || process.cwd();
          const rel = filename ? path.relative(root, filename).split(path.sep).join('/') : 'unknown';

          const locals = new Map(); // local binding name -> traced export name
          for (const node of program.node.body) {
            if (!t.isImportDeclaration(node) || node.source.value !== SOURCE || node.importKind === 'type') continue;
            for (const s of node.specifiers) {
              if (t.isImportSpecifier(s) && s.importKind !== 'type') {
                const imported = t.isIdentifier(s.imported) ? s.imported.name : s.imported.value;
                if (TRACED[imported]) locals.set(s.local.name, TRACED[imported]);
              }
            }
          }
          if (!locals.size) return;

          const used = new Map(); // traced export name -> local identifier
          program.traverse({
            CallExpression(call) {
              const callee = call.node.callee;
              if (!t.isIdentifier(callee) || !locals.has(callee.name)) return;
              const binding = call.scope.getBinding(callee.name);
              if (!binding || binding.kind !== 'module') return;
              const exported = locals.get(callee.name);
              if (!used.has(exported)) used.set(exported, program.scope.generateUidIdentifier(exported));
              const loc = call.node.loc ? `${call.node.loc.start.line}:${call.node.loc.start.column + 1}` : '?';
              call.node.callee = t.identifier(used.get(exported).name);
              call.node.arguments.unshift(t.stringLiteral(`${rel}:${loc}`));
            },
          });
          if (!used.size) return;
          const decl = t.importDeclaration(
            [...used].map(([exported, local]) => t.importSpecifier(t.identifier(local.name), t.identifier(exported))),
            t.stringLiteral(TARGET)
          );
          program.unshiftContainer('body', decl);
        },
      },
    },
  };
};
