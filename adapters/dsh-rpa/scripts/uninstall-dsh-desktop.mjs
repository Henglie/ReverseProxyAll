import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import { buildUninstalledPatch } from './cordis-patch-util.mjs'

const args = process.argv.slice(2)
let profileDir =
  process.platform === 'win32'
    ? path.join(process.env.APPDATA || path.join(os.homedir(), 'AppData', 'Roaming'), 'dsh-desktop', 'harness', 'profiles', 'desktop')
    : path.join(os.homedir(), '.dsh', 'profiles', 'default')

for (let i = 0; i < args.length; i++) {
  if (args[i] === '--profile-dir' && args[i + 1]) profileDir = path.resolve(args[++i])
}

const patchPath = path.join(profileDir, 'cordis.patch.yml')
if (fs.existsSync(patchPath)) {
  const existing = fs.readFileSync(patchPath, 'utf8')
  fs.writeFileSync(patchPath, buildUninstalledPatch(existing), 'utf8')
}

function removeTreeBestEffort(dir) {
  let lockedFiles = []
  try {
    fs.rmSync(dir, { recursive: true, force: true })
    return lockedFiles
  } catch (err) {
    if (!err || (err.code !== 'EBUSY' && err.code !== 'EPERM')) {
      throw err
    }
  }
  // Windows: if DSH Desktop is running, dist/rpa_core.node is DLL-locked; remove everything else cleanly and warn.
  const walkRemove = (cur) => {
    for (const entry of fs.readdirSync(cur, { withFileTypes: true })) {
      const full = path.join(cur, entry.name)
      if (entry.isDirectory()) {
        walkRemove(full)
        try {
          fs.rmdirSync(full)
        } catch {
          // directory still holds a locked file
        }
      } else {
        try {
          fs.unlinkSync(full)
        } catch (err) {
          if (err && (err.code === 'EBUSY' || err.code === 'EPERM')) {
            lockedFiles.push(full)
          } else {
            throw err
          }
        }
      }
    }
  }
  if (fs.existsSync(dir)) {
    walkRemove(dir)
    try {
      fs.rmdirSync(dir)
    } catch {
      // ignore if locked file remains
    }
  }
  return lockedFiles
}

const targetDir = path.join(profileDir, 'local-plugins', 'dsh-rpa')
let locked = []
if (fs.existsSync(targetDir)) {
  locked = removeTreeBestEffort(targetDir)
}

console.log(`[dsh-rpa] Uninstalled dsh-rpa from DSH profile: ${profileDir}`)
if (locked.length > 0) {
  console.warn(
    `[dsh-rpa] Note: ${locked.length} file(s) were locked by a running DSH Desktop process (${locked.join(', ')}). ` +
      'dsh-rpa has already been removed from cordis.patch.yml; close DSH Desktop and delete local-plugins/dsh-rpa if desired.',
  )
}
