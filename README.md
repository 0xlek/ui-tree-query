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
npx expo install @0xlek/ui-tree-query          # or @0xlek/ui-tree-query@canary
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

Publishing runs in GitHub Actions (`.github/workflows/ci.yml`) after the tests pass.

- Canary (test releases): every push to `main`, or a manual run on any branch, publishes `<next>-canary.<run>.<sha>` under the `canary` dist-tag. Install with `@0xlek/ui-tree-query@canary` and `@0xlek/ui-tree-query-cli@canary`.
- Prod: pushing a `v*` tag publishes the package.json version under `latest`.

```sh
npm run release -- patch     # prod: bump both packages, commit, tag, push
npm run release -- --current # prod: tag and push the current version
gh workflow run CI --ref <branch>  # canary from any branch
```
