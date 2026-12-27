# Quick start

## 1. Get the engine

The launcher links against MochiBerry statically. You need a checkout with:

```
build_manual/libmbjs.a
```

Clone it and point `MOCHIBERRY_DIR` at it:

```sh
git clone https://github.com/Mochi-Berry/libmochiberry.git
export MOCHIBERRY_DIR=$PWD/libmochiberry
```

## 2. Build the launcher

```sh
cd takegawa
bash build.sh          # writes ./takegawa (or ./takegawa.exe on Windows)
```

If you only want to run the CLI without compiling C, use the engine directly:

```sh
mbjs -m takegawa.js version
```

## 3. Make a project

```sh
takegawa init --mochi
```

writes `package.json` and `mochi.json`:

```json
// package.json
{ "name": "berry-app", "version": "0.1.0", "dependencies": { "memcore": "^1.0.0" } }
```

```json
// mochi.json
{ "kind": "project", "moduleDirs": ["mochi_modules", "node_modules"] }
```

## 4. Add packages

A native module (`mochi_modules/`):

```sh
takegawa add file:./vendor/memcore
```

A JS package (`node_modules/`):

```sh
takegawa add leftpad@^1.3.0
```

## 5. Verify

```sh
takegawa ci          # tree matches the lockfile?
takegawa verify      # store contents still hash correctly?
takegawa doctor      # engine + store + env all sane?
```

## 6. Run it

```sh
mbjs -m ./app.js
takegawa run start
```
