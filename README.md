# ui-tree-query

UI tree query native module

## Install (GitHub Packages)

Both packages are published to the private GitHub npm registry. Point the `@0xlek` scope at it and authenticate with a token that has `read:packages`:

```sh
echo "@0xlek:registry=https://npm.pkg.github.com" >> .npmrc
npm config set //npm.pkg.github.com/:_authToken "$(gh auth token)"
```

App (dev builds only):

```sh
npx expo install @0xlek/ui-tree-query
```

```json
{ "expo": { "plugins": [["@0xlek/ui-tree-query", { "url": "ws://192.168.1.10:8347", "label": "my-app" }]] } }
```

CLI and server:

```sh
npm install -g @0xlek/ui-tree-query-cli
uitq serve
```

## Release

```sh
npm run release:dry          # tests, then npm publish --dry-run
npm run release -- patch     # bump both packages, commit, tag, publish, push
```
