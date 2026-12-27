# berry-app

A working example: one JS package from `node_modules/`, one native module from
`mochi_modules/`, one app that imports both.

```
berry-app/
├── app.js            # imports the JS package and the native module
├── package.json      # kind: project
├── mochi.json        # kind: project, moduleDirs
├── vendor/
│   ├── leftpad/      # a JS package (node_modules)
│   └── memcore/      # a native module (mochi_modules), built from source
└── build.sh          # compiles memcore and links it into the app
```

## Run it

```sh
cd examples/berry-app
bash build.sh          # compiles memcore, installs both packages, links them
takegawa run start     # or: mbjs -m app.js
```

Expected output:

```
leftpad.pad("berry", 4) -> "berry!"
memcore.bump(41)       -> 42
memcore.version        -> 1.0.0
memcore.abi            -> MB_ABI
```

## What it demonstrates

- `mochi_modules/` and `node_modules/` are populated separately, from the
  `kind` declared in each package's `mochi.json`
- the lockfile keys the entries `node_modules/left-pad` and
  `mochi_modules/memcore`
- `takegawa ci` passes with no network
