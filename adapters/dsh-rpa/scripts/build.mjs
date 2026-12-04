import fs from 'node:fs'
import path from 'node:path'
import moduleApi from 'node:module'
import { fileURLToPath } from 'node:url'

const rootDir = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..')
const repoRoot = path.resolve(rootDir, '..', '..')
const srcDir = path.join(rootDir, 'src')
const uiSrcDir = path.join(rootDir, 'ui')
const distDir = path.join(rootDir, 'dist')
const uiDistDir = path.join(distDir, 'ui')

fs.mkdirSync(distDir, { recursive: true })
fs.mkdirSync(uiDistDir, { recursive: true })

if (typeof moduleApi.stripTypeScriptTypes !== 'function') {
  throw new Error('Node >= 22.13 with module.stripTypeScriptTypes is required to build dsh-rpa offline.')
}

const files = fs.readdirSync(srcDir).filter((f) => f.endsWith('.ts'))
for (const file of files) {
  const srcPath = path.join(srcDir, file)
  const tsCode = fs.readFileSync(srcPath, 'utf8')
  const jsCode = moduleApi.stripTypeScriptTypes(tsCode, { mode: 'strip' })
  const baseName = file.replace(/\.ts$/, '')
  fs.writeFileSync(path.join(distDir, `${baseName}.js`), jsCode, 'utf8')
  fs.writeFileSync(path.join(distDir, `${baseName}.d.ts`), tsCode, 'utf8')
}

// Copy embedded Material 3 Indigo UI assets into dist/ui/
for (const uiFile of ['widget.js', 'widget.css']) {
  const src = path.join(uiSrcDir, uiFile)
  if (!fs.existsSync(src)) {
    throw new Error(`Missing embedded UI asset: ${src}`)
  }
  fs.copyFileSync(src, path.join(uiDistDir, uiFile))
}

// Copy compiled in-process C++17 Node-API addon into dist/rpa_core.node
const addonSrc = path.join(repoRoot, 'build', 'release', 'bin', 'rpa_core.node')
if (fs.existsSync(addonSrc)) {
  fs.copyFileSync(addonSrc, path.join(distDir, 'rpa_core.node'))
  console.log(`[dsh-rpa] Bundled native addon: ${path.join(distDir, 'rpa_core.node')}`)
} else {
  console.warn(`[dsh-rpa] Warning: ${addonSrc} not found — run build_x64.bat to bundle in-process rpa_core.node`)
}

console.log(`[dsh-rpa] Built ${files.length} ESM modules + embedded M3 UI into ${distDir}`)
