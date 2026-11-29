'use strict';

// Whether a reply was built from a complete React walk. Pure, for the CLI and its tests.

const WALK = new Set(['tree', 'measure', 'fits', 'squeezed', 'testids', 'styles', 'covered', 'layers', 'touchmap', 'pressstate', 'align', 'perfnodes']);

const REASONS = {
  truncated: 'the React tree is larger than the walker reads at once, so part of it (the most recently mounted screens) is missing',
  'no-fiber-roots': 'no React tree was found (the app is reloading, or React has not rendered yet)',
};

/** Why the reply cannot be trusted as a whole, or null when it can. */
function incomplete(cmd, res) {
  if (!WALK.has(cmd) || !res || res.ok === false) return null;
  const r = res.result || {};
  if (r.error) return String(r.error);
  if (r.reactError) return REASONS[r.reactError] || String(r.reactError);
  return null;
}

module.exports = { incomplete, WALK };
