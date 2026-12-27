#!/usr/bin/env node
'use strict';

const fs = require('fs');
const http = require('http');
const https = require('https');
const os = require('os');
const path = require('path');
const { spawnSync } = require('child_process');

const pkg = require(path.join(__dirname, '..', 'package.json'));

const DEFAULT_REPO = 'Mochi-Berry/libmochiberry';
const MAX_REDIRECTS = 10;

function getTargetAsset() {
  const version = pkg.version;
  const tag = version.startsWith('v') ? version : `v${version}`;
  const platform = process.platform;
  const arch = process.arch;

  if (platform === 'linux' && arch === 'x64') {
    return { tag, assetName: `mbjs-${tag}-linux-x86_64`, localName: 'mbjs' };
  }
  if (platform === 'win32' && arch === 'x64') {
    return { tag, assetName: `mbjs-${tag}-windows-x86_64.exe`, localName: 'mbjs.exe' };
  }

  throw new Error(
    `Unsupported platform/arch: ${platform}/${arch}. ` +
    `Prebuilt binaries are currently available for linux/x64 and win32/x64.`
  );
}

function getInstallPath(assetName) {
  const pkgBinDir = path.join(__dirname, '..', '.bin');
  try {
    fs.mkdirSync(pkgBinDir, { recursive: true });
    fs.accessSync(pkgBinDir, fs.constants.W_OK);
    return path.join(pkgBinDir, assetName);
  } catch {
    const cacheDir = path.join(os.homedir(), '.cache', 'libmochiberry', 'bin');
    fs.mkdirSync(cacheDir, { recursive: true });
    return path.join(cacheDir, assetName);
  }
}

function downloadFile(url, destPath, redirects = 0) {
  return new Promise((resolve, reject) => {
    if (redirects > MAX_REDIRECTS) {
      reject(new Error(`Too many redirects while downloading ${url}`));
      return;
    }

    const client = url.startsWith('https://') ? https : http;
    const req = client.get(
      url,
      { headers: { 'User-Agent': `libmochiberry-npm/${pkg.version}` } },
      (res) => {
        if (res.statusCode >= 300 && res.statusCode < 400 && res.headers.location) {
          res.resume();
          const nextUrl = new URL(res.headers.location, url).toString();
          resolve(downloadFile(nextUrl, destPath, redirects + 1));
          return;
        }

        if (res.statusCode !== 200) {
          res.resume();
          reject(new Error(`Failed to download ${url} (HTTP ${res.statusCode})`));
          return;
        }

        const tmpPath = `${destPath}.tmp-${process.pid}`;
        const file = fs.createWriteStream(tmpPath);

        res.pipe(file);

        file.on('finish', () => {
          file.close(() => {
            try {
              if (process.platform !== 'win32') {
                fs.chmodSync(tmpPath, 0o755);
              }
              fs.renameSync(tmpPath, destPath);
              resolve(destPath);
            } catch (err) {
              try { fs.unlinkSync(tmpPath); } catch {}
              reject(err);
            }
          });
        });

        file.on('error', (err) => {
          try { fs.unlinkSync(tmpPath); } catch {}
          reject(err);
        });
      }
    );

    req.on('error', reject);
  });
}

async function ensureBinary() {
  if (process.env.MBJS_BINARY_PATH && fs.existsSync(process.env.MBJS_BINARY_PATH)) {
    return process.env.MBJS_BINARY_PATH;
  }

  const { tag, assetName } = getTargetAsset();
  const destPath = getInstallPath(assetName);

  if (fs.existsSync(destPath)) {
    return destPath;
  }

  const repo = process.env.MBJS_REPO || DEFAULT_REPO;
  const url =
    process.env.MBJS_BINARY_URL ||
    `https://github.com/${repo}/releases/download/${tag}/${assetName}`;

  console.error(`[mbjs] Downloading ${assetName} from ${url} ...`);
  await downloadFile(url, destPath);
  console.error(`[mbjs] Installed binary at ${destPath}`);
  return destPath;
}

async function main() {
  const args = process.argv.slice(2);
  const installOnly = args.includes('--install-only');

  const binPath = await ensureBinary();
  if (installOnly) {
    return;
  }

  const result = spawnSync(binPath, args, { stdio: 'inherit' });
  if (result.error) {
    throw result.error;
  }
  process.exit(result.status === null ? 1 : result.status);
}

main().catch((err) => {
  console.error(`[mbjs] Error: ${err.message}`);
  process.exit(1);
});
