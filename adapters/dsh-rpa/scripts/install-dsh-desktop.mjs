import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import { fileURLToPath } from 'node:url'
import { buildInstalledPatch } from './cordis-patch-util.mjs'

const pluginRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..')
const args = process.argv.slice(2)

let profileDir =
  process.platform === 'win32'
    ? path.join(process.env.APPDATA || path.join(os.homedir(), 'AppData', 'Roaming'), 'dsh-desktop', 'harness', 'profiles', 'desktop')
    : path.join(os.homedir(), '.dsh', 'profiles', 'default')
let dryRun = false

for (let i = 0; i < args.length; i++) {
  if (args[i] === '--profile-dir' && args[i + 1]) profileDir = path.resolve(args[++i])
  else if (args[i] === '--dry-run') dryRun = true
}

const distIndex = path.join(pluginRoot, 'dist', 'index.js')
const distAddon = path.join(pluginRoot, 'dist', 'rpa_core.node')
const distIcon = path.join(pluginRoot, 'dist', 'ui', 'icon.png')
if (!fs.existsSync(distIndex)) {
  console.error('[dsh-rpa] Missing dist/index.js — run `node scripts/build.mjs` first.')
  process.exit(1)
}
if (!fs.existsSync(distAddon)) {
  console.error('[dsh-rpa] Missing dist/rpa_core.node — run build_x64.bat and `node scripts/build.mjs` first.')
  process.exit(1)
}
if (!fs.existsSync(distIcon)) {
  console.error('[dsh-rpa] Missing dist/ui/icon.png — run `node scripts/build.mjs` first.')
  process.exit(1)
}

if (!fs.existsSync(profileDir)) {
  console.error(`[dsh-rpa] DSH profile directory not found at: ${profileDir}`)
  console.error('Pass --profile-dir <path> if your DSH profile is stored elsewhere.')
  process.exit(1)
}

const pluginPkg = JSON.parse(fs.readFileSync(path.join(pluginRoot, 'package.json'), 'utf8'))
const version = pluginPkg.version || '0.1.1'
const patchPath = path.join(profileDir, 'cordis.patch.yml')
const targetDir = path.join(profileDir, 'local-plugins', 'dsh-rpa')
const relativeEntry = './local-plugins/dsh-rpa/dist/index.js'

function buildNextPatch(existing) {
  return buildInstalledPatch(existing, relativeEntry)
}

function copyTreeSafe(srcDir, dstDir) {
  fs.mkdirSync(dstDir, { recursive: true })
  for (const entry of fs.readdirSync(srcDir, { withFileTypes: true })) {
    const s = path.join(srcDir, entry.name)
    const d = path.join(dstDir, entry.name)
    if (entry.isDirectory()) {
      copyTreeSafe(s, d)
    } else {
      try {
        fs.copyFileSync(s, d)
      } catch (err) {
        if (err && (err.code === 'EBUSY' || err.code === 'EPERM') && fs.existsSync(d)) {
          // On Windows a loaded .node DLL cannot be overwritten in-place, but CAN be renamed aside!
          const stale = `${d}.old-${Date.now()}`
          fs.renameSync(d, stale)
          fs.copyFileSync(s, d)
        } else {
          throw err
        }
      }
    }
  }
}

const rawPatch = fs.existsSync(patchPath) ? fs.readFileSync(patchPath, 'utf8') : '[]\n'
const nextPatch = buildNextPatch(rawPatch)

if (dryRun) {
  console.log('[dsh-rpa] DRY RUN — planned market-safe cordis.patch.yml install:')
  console.log('  Profile dir:', profileDir)
  console.log('  Patch file:', patchPath)
  console.log('  Plugin runtime dir:', targetDir)
  console.log('  Cordis module specifier:', relativeEntry)
  process.exit(0)
}

// Backup original cordis.patch.yml once
const backupPath = path.join(profileDir, 'cordis.patch.yml.rpa-backup')
if (fs.existsSync(patchPath) && !fs.existsSync(backupPath)) {
  fs.writeFileSync(backupPath, rawPatch, 'utf8')
}

// Copy built ESM bundle into ASCII relative path inside profile dir (never touches market-managed package.json)
fs.mkdirSync(targetDir, { recursive: true })
for (const entry of ['package.json', 'cordis.patch.yml']) {
  fs.copyFileSync(path.join(pluginRoot, entry), path.join(targetDir, entry))
}
function pruneStaleInstalledFiles(dstDir) {
  if (!fs.existsSync(dstDir)) return
  for (const entry of fs.readdirSync(dstDir, { withFileTypes: true })) {
    const p = path.join(dstDir, entry.name)
    if (entry.isDirectory()) {
      pruneStaleInstalledFiles(p)
    } else if (entry.name.endsWith('.d.ts') || /\.old-\d+$/.test(entry.name)) {
      try {
        fs.unlinkSync(p)
      } catch {
        // File may still be DLL-locked by a running DSH Desktop process; ignore gracefully.
      }
    }
  }
}

const dstDist = path.join(targetDir, 'dist')
pruneStaleInstalledFiles(dstDist)
copyTreeSafe(path.join(pluginRoot, 'dist'), dstDist)

fs.writeFileSync(patchPath, nextPatch, 'utf8')
console.log(`[dsh-rpa] Installed dsh-rpa@${version} (embedded plugin + rpa_core.node + M3 drawer) into: ${profileDir}`)
console.log(`[dsh-rpa] Entry: ${relativeEntry}`)
console.log('[dsh-rpa] Existing DSH market plugins and package.json were NOT modified.')
console.log('[dsh-rpa] Restart DSH Desktop — the RPA drawer pill and rpa/* models will load automatically in-process.')
