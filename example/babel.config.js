module.exports = function (api) {
  api.cache(true);
  return {
    presets: ['babel-preset-expo'],
    // Records every Reanimated interpolate / interpolateColor call into running trace recordings (dev only).
    plugins: [require.resolve('../packages/ui-tree-query/babel')],
  };
};
