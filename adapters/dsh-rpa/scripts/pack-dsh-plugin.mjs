#!/usr/bin/env node
/**
 * Build a clean, whitelisted standard DSH plugin package (.tgz) for dsh-rpa.
 *
 * Output format: standard npm/DSH bundle tarball (package/ root), directly installable
 * from DSH Desktop ("插件 -> 添加插件" using local absolute .tgz path) or `dsh plugin add`.
 * Contains ONLY runtime plugin files (dist/*.js, dist/rpa_core.node, dist/ui/*, icon.png,
 * locale/*.json, cordis.patch.yml, package.json, README.md, LICENSE, NOTICE) — NO .exe,
 * NO source/build artifacts, and NO internal engineering docs.
 */

import crypto from 'node:crypto'
import { execFileSync } from 'node:child_process'
import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const scriptDir = path.dirname(fileURLToPath(import.meta.url))
const adapterDir = path.resolve(scriptDir, '..')
const repoRoot = path.resolve(adapterDir, '..', '..')

function parseArgs(argv) {
  let outDir = path.join(repoRoot, 'dist')
  let outFile = ''
  for (let i = 2; i < argv.length; i++) {
    if (argv[i] === '--out-dir' && argv[i + 1]) {
      outDir = path.resolve(argv[++i])
    } else if (argv[i] === '--out-file' && argv[i + 1]) {
      outFile = path.resolve(argv[++i])
    }
  }
  return { outDir, outFile }
}

function readCmakeVersion() {
  const cmakePath = path.join(repoRoot, 'CMakeLists.txt')
  const txt = fs.readFileSync(cmakePath, 'utf8')
  const m = /project\s*\(\s*ReverseProxyAll\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)\b/i.exec(txt)
  if (!m) throw new Error('Cannot parse project version from CMakeLists.txt')
  return m[1]
}

function sha256File(filePath) {
  const hash = crypto.createHash('sha256')
  hash.update(fs.readFileSync(filePath))
  return hash.digest('hex')
}

function assertExists(filePath, label) {
  if (!fs.existsSync(filePath)) {
    throw new Error(`Missing required file (${label}): ${filePath}`)
  }
}

function main() {
  const { outDir, outFile } = parseArgs(process.argv)
  const pkgPath = path.join(adapterDir, 'package.json')
  const pkg = JSON.parse(fs.readFileSync(pkgPath, 'utf8'))
  const cmakeVersion = readCmakeVersion()

  if (pkg.version !== cmakeVersion) {
    throw new Error(`Version mismatch: package.json=${pkg.version}, CMakeLists.txt=${cmakeVersion}`)
  }

  const iconPath = path.join(adapterDir, 'icon.png')
  assertExists(iconPath, 'plugin icon')
  const iconBytes = fs.readFileSync(iconPath)
  if (iconBytes.length > 256 * 1024) {
    throw new Error(`icon.png exceeds DSH 256 KiB limit (${iconBytes.length} bytes)`)
  }
  if (iconBytes[0] !== 0x89 || iconBytes[1] !== 0x50 || iconBytes[2] !== 0x4e || iconBytes[3] !== 0x47) {
    throw new Error('icon.png is not a valid PNG file')
  }

  const requiredDistJs = [
    'index.js',
    'adapter.js',
    'client.js',
    'dsh-types.js',
    'native-bridge.js',
    'small-model.js',
    'smart-config.js',
    'smart-router.js',
    'translate.js',
  ]
  const requiredUi = ['widget.js', 'widget.css', 'icon.png']
  const requiredLocales = ['zh.json', 'en.json']

  const stageRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'dsh-rpa-pack-'))
  try {
    const stagePkgDir = path.join(stageRoot, 'pkg')
    fs.mkdirSync(path.join(stagePkgDir, 'dist', 'ui'), { recursive: true })
    fs.mkdirSync(path.join(stagePkgDir, 'locale'), { recursive: true })

    // 1. Whitelisted manifest & DSH bundle metadata
    const packedPkg = {
      ...pkg,
      files: [
        'dist',
        'icon.png',
        'locale',
        'cordis.patch.yml',
        'README.md',
        'LICENSE',
        'NOTICE',
      ],
    }
    // Strip repo-dev scripts from packed bundle manifest so end users never see dev-only scripts
    delete packedPkg.scripts
    fs.writeFileSync(path.join(stagePkgDir, 'package.json'), JSON.stringify(packedPkg, null, 2) + '\n', 'utf8')

    for (const [src, dst] of [
      [path.join(adapterDir, 'cordis.patch.yml'), path.join(stagePkgDir, 'cordis.patch.yml')],
      [iconPath, path.join(stagePkgDir, 'icon.png')],
      [path.join(adapterDir, 'README.md'), path.join(stagePkgDir, 'README.md')],
      [path.join(repoRoot, 'LICENSE'), path.join(stagePkgDir, 'LICENSE')],
      [path.join(repoRoot, 'NOTICE'), path.join(stagePkgDir, 'NOTICE')],
    ]) {
      assertExists(src, path.basename(dst))
      fs.copyFileSync(src, dst)
    }

    for (const loc of requiredLocales) {
      const src = path.join(adapterDir, 'locale', loc)
      assertExists(src, `locale/${loc}`)
      fs.copyFileSync(src, path.join(stagePkgDir, 'locale', loc))
    }

    for (const f of requiredDistJs) {
      const src = path.join(adapterDir, 'dist', f)
      assertExists(src, `dist/${f}`)
      fs.copyFileSync(src, path.join(stagePkgDir, 'dist', f))
    }

    const addonSrc = path.join(adapterDir, 'dist', 'rpa_core.node')
    assertExists(addonSrc, 'dist/rpa_core.node')
    fs.copyFileSync(addonSrc, path.join(stagePkgDir, 'dist', 'rpa_core.node'))

    for (const f of requiredUi) {
      const src = path.join(adapterDir, 'dist', 'ui', f)
      assertExists(src, `dist/ui/${f}`)
      fs.copyFileSync(src, path.join(stagePkgDir, 'dist', 'ui', f))
    }

    // 2. Pack via `npm pack` into stageRoot (standard npm/pnpm tarball with `package/` prefix)
    let packOut = ''
    if (process.platform === 'win32') {
      const npmCliJs = path.join(path.dirname(process.execPath), 'node_modules', 'npm', 'bin', 'npm-cli.js')
      if (fs.existsSync(npmCliJs)) {
        packOut = execFileSync(process.execPath, [npmCliJs, 'pack', '--pack-destination', stageRoot], {
          cwd: stagePkgDir,
          encoding: 'utf8',
          stdio: ['ignore', 'pipe', 'pipe'],
        }).trim()
      } else {
        packOut = execFileSync(process.env.ComSpec || 'cmd.exe', ['/d', '/s', '/c', `npm pack --pack-destination "${stageRoot}"`], {
          cwd: stagePkgDir,
          encoding: 'utf8',
          stdio: ['ignore', 'pipe', 'pipe'],
        }).trim()
      }
    } else {
      packOut = execFileSync('npm', ['pack', '--pack-destination', stageRoot], {
        cwd: stagePkgDir,
        encoding: 'utf8',
        stdio: ['ignore', 'pipe', 'pipe'],
      }).trim()
    }
    const tgzName = packOut.split(/\r?\n/).filter(Boolean).pop()
    const producedTgz = path.join(stageRoot, tgzName)
    assertExists(producedTgz, 'produced .tgz')

    // 3. Audit tarball entries strictly (zero .exe, zero .pdb, zero .d.ts, zero internal docs)
    const tarList = execFileSync('tar', ['-tzf', producedTgz], { encoding: 'utf8' })
      .split(/\r?\n/)
      .filter(Boolean)
    const forbidden = /\.(exe|pdb|obj|lib|d\.ts|cmd|bat|ps1)$|agent\.md|PROGRESS\.md|多Agent协作|发布清单|资料\//i
    const badEntries = tarList.filter((e) => !e.startsWith('package/') || forbidden.test(e))
    if (badEntries.length > 0) {
      throw new Error(`Tarball whitelist audit failed! Unexpected entries:\n${badEntries.join('\n')}`)
    }

    const finalPath = outFile || path.join(outDir, `${pkg.name}-${pkg.version}.tgz`)
    fs.mkdirSync(path.dirname(finalPath), { recursive: true })
    fs.copyFileSync(producedTgz, finalPath)

    const stat = fs.statSync(finalPath)
    const sha256 = sha256File(finalPath)
    console.log(`[dsh-rpa] Packed standard DSH plugin bundle: ${finalPath}`)
    console.log(`[dsh-rpa] Version: ${pkg.version}`)
    console.log(`[dsh-rpa] Size: ${stat.size} bytes`)
    console.log(`[dsh-rpa] SHA-256: ${sha256}`)
    console.log(`[dsh-rpa] Entries (${tarList.length}):`)
    for (const entry of tarList) {
      console.log(`  - ${entry}`)
    }
  } finally {
    fs.rmSync(stageRoot, { recursive: true, force: true })
  }
}

main()
