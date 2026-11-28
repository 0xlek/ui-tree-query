'use strict';

// Babel plugin: in development, rewrites calls to Reanimated's `interpolate` and `interpolateColor`
// in app code to traced copies that record input, output, ranges and extrapolation into running
// trace recordings, labelled with the call site (file:line:column). Production builds and files in
// node_modules are left untouched. Add it before the presets' plugins run:
//
//   plugins: ['@0xlek/ui-tree-query/babel']

const path = require('path');

const TRACED = { interpolate: '__uitqInterpolate', interpolateColor: '__uitqInterpolateColor' };
const SOURCE = 'react-native-reanimated';
const TARGET = '@0xlek/ui-tree-query/js/reanimated';

module.exports = function uitqTraceBabel(api, options = {}) {
  const t = api.types;
  const env = typeof api.env === 'function' ? api.env() : process.env.NODE_ENV;
  const enabled = options.enabled !== undefined ? !!options.enabled : env !== 'production' && process.env.NODE_ENV !== 'production';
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
