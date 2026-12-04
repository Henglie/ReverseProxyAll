import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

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
if (!fs.existsSync(distIndex)) {
  console.error('[dsh-rpa] Missing dist/index.js — run `node scripts/build.mjs` first.')
  process.exit(1)
}

if (!fs.existsSync(profileDir)) {
  console.error(`[dsh-rpa] DSH profile directory not found at: ${profileDir}`)
  console.error('Pass --profile-dir <path> if your DSH profile is stored elsewhere.')
  process.exit(1)
}

const pluginPkg = JSON.parse(fs.readFileSync(path.join(pluginRoot, 'package.json'), 'utf8'))
const version = pluginPkg.version || '0.0.1'
const patchPath = path.join(profileDir, 'cordis.patch.yml')
const targetDir = path.join(profileDir, 'local-plugins', 'dsh-rpa')
const relativeEntry = './local-plugins/dsh-rpa/dist/index.js'

const BEGIN_MARK = '# BEGIN dsh-rpa (managed by ReverseProxyAll)'
const END_MARK = '# END dsh-rpa'
const managedBlock = [
  BEGIN_MARK,
  '- insert:',
  '    - id: dsh-rpa',
  `      name: '${relativeEntry}'`,
  END_MARK,
].join('\n')

function buildNextPatch(existing) {
  // Preserve any user/DSH entries (like agent-default-model) even if DSH appended them before # END dsh-rpa.
  const beginEsc = BEGIN_MARK.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')
  const endEsc = END_MARK.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')
  const blockRe = new RegExp(`${beginEsc}([\\s\\S]*?)${endEsc}\\r?\\n?`, 'g')
  const preservedInside = []
  let cleaned = existing.replace(blockRe, (_match, inner) => {
    const withoutInsert = String(inner).replace(
      /- insert:\s*\r?\n\s*- id:\s*dsh-rpa\s*\r?\n\s*name:\s*['"]?\.\/local-plugins\/dsh-rpa\/dist\/index\.js['"]?\s*\r?\n?/g,
      '',
    ).trim()
    if (withoutInsert) preservedInside.push(withoutInsert)
    return ''
  })
  if (preservedInside.length > 0) {
    cleaned = `${cleaned.replace(/\s*$/, '')}\n${preservedInside.join('\n')}\n`
  }
  // Auto-upgrade legacy RPA preset model IDs in user's agent-default-model block if present
  cleaned = cleaned
    .replace(/(\bmodel:\s*['"]?)web-ai-text(['"]?)/g, '$1rpa-text$2')
    .replace(/(\bmodel:\s*['"]?)web-ai-limited-files(['"]?)/g, '$1rpa-files$2')
    .replace(/(\bmodel:\s*['"]?)web-ai-zip-bundle(['"]?)/g, '$1rpa-zip$2')
  const stripped = cleaned.replace(/^\s*#.*$/gm, '').trim()
  if (stripped === '' || stripped === '[]') {
    const comments = cleaned
      .split(/\r?\n/)
      .filter((line) => line.trim().startsWith('#'))
      .join('\n')
    return (comments ? `${comments}\n` : '') + `${managedBlock}\n`
  }
  return `${cleaned.replace(/\s*$/, '')}\n\n${managedBlock}\n`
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
const dstDist = path.join(targetDir, 'dist')
copyTreeSafe(path.join(pluginRoot, 'dist'), dstDist)

fs.writeFileSync(patchPath, nextPatch, 'utf8')
console.log(`[dsh-rpa] Installed dsh-rpa@${version} (embedded plugin + rpa_core.node + M3 drawer) into: ${profileDir}`)
console.log(`[dsh-rpa] Entry: ${relativeEntry}`)
console.log('[dsh-rpa] Existing DSH market plugins and package.json were NOT modified.')
console.log('[dsh-rpa] Restart DSH Desktop — the RPA drawer pill and rpa/* models will load automatically in-process.')
