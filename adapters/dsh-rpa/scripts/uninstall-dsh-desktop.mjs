import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'

const args = process.argv.slice(2)
let profileDir =
  process.platform === 'win32'
    ? path.join(process.env.APPDATA || path.join(os.homedir(), 'AppData', 'Roaming'), 'dsh-desktop', 'harness', 'profiles', 'desktop')
    : path.join(os.homedir(), '.dsh', 'profiles', 'default')

for (let i = 0; i < args.length; i++) {
  if (args[i] === '--profile-dir' && args[i + 1]) profileDir = path.resolve(args[++i])
}

const BEGIN_MARK = '# BEGIN dsh-rpa (managed by ReverseProxyAll)'
const END_MARK = '# END dsh-rpa'

const patchPath = path.join(profileDir, 'cordis.patch.yml')
if (fs.existsSync(patchPath)) {
  const existing = fs.readFileSync(patchPath, 'utf8')
  const cleaned = existing.replace(
    new RegExp(`${BEGIN_MARK.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}[\\s\\S]*?${END_MARK.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}\\r?\\n?`, 'g'),
    '',
  )
  const nonComment = cleaned.replace(/^\s*#.*$/gm, '').trim()
  if (nonComment === '') {
    const comments = cleaned
      .split(/\r?\n/)
      .filter((line) => line.trim().startsWith('#'))
      .join('\n')
    fs.writeFileSync(patchPath, (comments ? `${comments}\n` : '') + '[]\n', 'utf8')
  } else {
    fs.writeFileSync(patchPath, `${cleaned.trimEnd()}\n`, 'utf8')
  }
}

const targetDir = path.join(profileDir, 'local-plugins', 'dsh-rpa')
if (fs.existsSync(targetDir)) {
  fs.rmSync(targetDir, { recursive: true, force: true })
}

console.log(`[dsh-rpa] Cleanly uninstalled dsh-rpa from DSH profile: ${profileDir}`)
