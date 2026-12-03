// expo comes from the app (no peer is declared, so a strict linker may not place it beside this package).
function configPlugins() {
  try {
    return require('expo/config-plugins');
  } catch {
    return require(require.resolve('expo/config-plugins', { paths: [process.cwd()] }));
  }
}
const { withInfoPlist, withAndroidManifest, AndroidConfig } = configPlugins();

const OPTIONS = ['url', 'iosUrl', 'androidUrl', 'label'];
const META_URL = 'expo.modules.uitreequery.URL';
const META_LABEL = 'expo.modules.uitreequery.LABEL';

/**
 * Validates plugin options and returns the values to write per platform.
 * `url` sets both platforms; `iosUrl`/`androidUrl` override it. `label` tells apart
 * several installs of the same app (flavors, test users) in the server's device list.
 */
function resolveOptions(options) {
  if (options == null) return { ios: {}, android: {} };
  if (typeof options !== 'object' || Array.isArray(options)) {
    throw new Error('ui-tree-query: plugin options must be an object, e.g. { "url": "ws://192.168.1.10:8347" }');
  }
  for (const key of Object.keys(options)) {
    if (!OPTIONS.includes(key)) throw new Error(`ui-tree-query: unknown option "${key}". Valid options: ${OPTIONS.join(', ')}`);
  }
  const checkUrl = (name) => {
    const value = options[name];
    if (value == null) return undefined;
    if (typeof value !== 'string' || !/^wss?:\/\/[^\s/]+/.test(value)) {
      throw new Error(`ui-tree-query: "${name}" must be a ws:// or wss:// URL, got ${JSON.stringify(value)}`);
    }
    return value;
  };
  const url = checkUrl('url');
  const iosUrl = checkUrl('iosUrl') ?? url;
  const androidUrl = checkUrl('androidUrl') ?? url;
  let label;
  if (options.label != null) {
    if (typeof options.label !== 'string' || !options.label.trim() || options.label.length > 64) {
      throw new Error('ui-tree-query: "label" must be a non-empty string of at most 64 characters');
    }
    label = options.label.trim();
  }
  return { ios: { url: iosUrl, label }, android: { url: androidUrl, label } };
}

function applyInfoPlist(plist, { url, label }) {
  if (url) plist.UiTreeQueryURL = url;
  if (label) plist.UiTreeQueryLabel = label;
  return plist;
}

function applyManifest(manifest, { url, label }) {
  const app = AndroidConfig.Manifest.getMainApplicationOrThrow(manifest);
  if (url) AndroidConfig.Manifest.addMetaDataItemToMainApplication(app, META_URL, url);
  if (label) AndroidConfig.Manifest.addMetaDataItemToMainApplication(app, META_LABEL, label);
  return manifest;
}

function withUiTreeQuery(config, options) {
  const { ios, android } = resolveOptions(options);
  if (ios.url || ios.label) {
    config = withInfoPlist(config, (c) => {
      applyInfoPlist(c.modResults, ios);
      return c;
    });
  }
  if (android.url || android.label) {
    config = withAndroidManifest(config, (c) => {
      applyManifest(c.modResults, android);
      return c;
    });
  }
  return config;
}

module.exports = withUiTreeQuery;
module.exports.resolveOptions = resolveOptions;
module.exports.applyInfoPlist = applyInfoPlist;
module.exports.applyManifest = applyManifest;
