import test from 'node:test'
import assert from 'node:assert/strict'
import fs from 'node:fs'
import http from 'node:http'
import os from 'node:os'
import path from 'node:path'
import { EventEmitter } from 'node:events'
import { execFileSync } from 'node:child_process'
import { createRequire } from 'node:module'
import { fileURLToPath } from 'node:url'

import { apply, name as pluginName, rpaTurnToDshChunks, serializeDshOptionsToRpaRequest } from '../dist/index.js'
import { extractFirstJsonBlock, hasExplicitProtocolEnvelope } from '../dist/smart-router.js'
import { buildInstalledPatch, buildUninstalledPatch } from '../scripts/cordis-patch-util.mjs'

const adapterRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..')

function makeMockHttpReq(method, url, headers = {}, bodyStr = '') {
  const ee = new EventEmitter()
  ee.method = method
  ee.url = url
  ee.headers = { host: '127.0.0.1:3721', ...headers }
  queueMicrotask(() => {
    if (bodyStr) ee.emit('data', Buffer.from(bodyStr, 'utf8'))
    ee.emit('end')
  })
  return ee
}

function makeMockHttpRes() {
  let resolveDone
  const done = new Promise((r) => {
    resolveDone = r
  })
  const headers = {}
  const res = {
    statusCode: 200,
    headers,
    body: '',
    done,
    setHeader(k, v) {
      headers[k.toLowerCase()] = v
    },
    writeHead(code, hdrs = {}) {
      res.statusCode = code
      for (const [k, v] of Object.entries(hdrs)) headers[k.toLowerCase()] = v
    },
    end(chunk = '') {
      res.rawBody = Buffer.isBuffer(chunk) ? chunk : Buffer.from(String(chunk), 'utf8')
      res.body = Buffer.isBuffer(chunk) ? chunk.toString('utf8') : String(chunk)
      resolveDone(res)
    },
  }
  return res
}

async function callRoute(routes, routePath, method = 'GET', headers = {}, bodyObj) {
  const route = routes.get(routePath)
  assert.ok(route, `Route ${routePath} should be registered`)
  const bodyStr = bodyObj !== undefined ? JSON.stringify(bodyObj) : ''
  const req = makeMockHttpReq(method, routePath, headers, bodyStr)
  const res = makeMockHttpRes()
  await route.handler(req, res)
  await res.done
  return res
}

test('Embedded dsh-rpa plugin: index-inject, fail-closed webServer routes, in-process rpa_core.node & multi-turn Agent Loop', async (t) => {
  assert.equal(pluginName, 'dsh-rpa')

  const tmpDataDir = fs.mkdtempSync(path.join(os.tmpdir(), 'rpa-dsh-embedded-'))
  const cleanupFns = []

  t.after(() => {
    for (const fn of cleanupFns.reverse()) {
      try {
        fn()
      } catch {
        // ignore
      }
    }
    try {
      fs.rmSync(tmpDataDir, { recursive: true, force: true })
    } catch {
      // ignore temp cleanup lock on Windows exit
    }
  })

  // Simulate Cordis / DSH Desktop host context faithfully:
  // 1) Events (`webserver/index-inject`) fire synchronously at boot BEFORE inject() callbacks.
  const eventListeners = new Map()
  const deferredInjects = []
  const routes = new Map()
  let tapIndexFn = null
  let registeredAdapter = null
  let registeredProviderRoutes = null
  let hostFenceMode = 'allow'

  const mockRoot = {
    on(evt, fn) {
      if (!eventListeners.has(evt)) eventListeners.set(evt, [])
      eventListeners.get(evt).push(fn)
      return () => {}
    },
    inject(deps, cb) {
      deferredInjects.push({ deps, cb })
      return () => {}
    },
    effect(fn) {
      const cleanup = fn()
      if (typeof cleanup === 'function') cleanupFns.push(cleanup)
      return () => {}
    },
    logger: { info() {}, warn() {}, error() {} },
  }

  apply(mockRoot, { providerId: 'rpa', dataDir: tmpDataDir, pollIntervalMs: 1000 })

  // 1. Verify webserver/index-inject is registered IMMEDIATELY before inject() resolves!
  const injectTable = []
  for (const fn of eventListeners.get('webserver/index-inject') || []) {
    fn(injectTable)
  }
  assert.equal(injectTable.length, 1)
  assert.equal(injectTable[0].kind, 'script')
  assert.ok(injectTable[0].text.includes('/dsh-rpa/widget.js'))
  assert.ok(injectTable[0].text.includes('onerror'))

  // Deduplication check
  for (const fn of eventListeners.get('webserver/index-inject') || []) {
    fn(injectTable)
  }
  assert.equal(injectTable.length, 1)

  // Now resolve deferred Cordis services (`llm` and `webServer` + `connection`).
  const serviceCtx = {
    llm: {
      registerAdapter(provRoutes, adapter) {
        registeredProviderRoutes = provRoutes
        registeredAdapter = adapter
        return () => {}
      },
    },
    webServer: {
      register(route) {
        assert.equal(route.kind, 'exact')
        routes.set(route.path, route)
        return () => routes.delete(route.path)
      },
      tapIndex(fn) {
        tapIndexFn = fn
        return () => {}
      },
    },
    get(key) {
      if (key === 'workspace') return { root: tmpDataDir }
      if (key === 'connection') {
        return {
          requestRejection() {
            if (hostFenceMode === 'throw') throw new Error('simulated fence error')
            if (hostFenceMode === 'deny401') return 401
            return null
          },
        }
      }
      return undefined
    },
    effect(fn) {
      const cleanup = fn()
      if (typeof cleanup === 'function') cleanupFns.push(cleanup)
      return () => {}
    },
    logger: { info() {}, warn() {}, error() {} },
  }

  for (const item of deferredInjects) {
    item.cb(serviceCtx)
  }

  assert.deepEqual(registeredProviderRoutes, ['rpa'])
  assert.ok(registeredAdapter)
  assert.equal(registeredAdapter.getClient().isInProcess(), true, 'Must run in-process via rpa_core.node')
  assert.equal(registeredAdapter.providerRetryPolicy('rpa').maxRetries, 0)

  // 2. Verify webServer routes & tapIndex for `dsh web`
  assert.ok(routes.has('/dsh-rpa/widget.js'))
  assert.ok(routes.has('/dsh-rpa/widget.css'))
  assert.ok(routes.has('/dsh-rpa/icon.png'))
  assert.ok(routes.has('/dsh-rpa/dashboard.json'))
  assert.ok(routes.has('/dsh-rpa/rpc'))
  assert.ok(tapIndexFn('<html><body></body></html>').includes('/dsh-rpa/widget.js'))

  // 3. Verify fail-closed trust fence security & official PNG icon route
  const okJs = await callRoute(routes, '/dsh-rpa/widget.js')
  assert.equal(okJs.statusCode, 200)
  assert.ok(okJs.body.includes('__RPA_DSH_WIDGET_MOUNTED__'))

  const okIcon = await callRoute(routes, '/dsh-rpa/icon.png')
  assert.equal(okIcon.statusCode, 200)
  assert.equal(okIcon.headers['content-type'], 'image/png')
  assert.ok(okIcon.rawBody.length > 500 && okIcon.rawBody[0] === 0x89 && okIcon.rawBody[1] === 0x50 && okIcon.rawBody[2] === 0x4e && okIcon.rawBody[3] === 0x47)
  assert.equal((await callRoute(routes, '/dsh-rpa/icon.png', 'GET', { host: 'evil.com' })).statusCode, 403)

  const badHost = await callRoute(routes, '/dsh-rpa/dashboard.json', 'GET', { host: 'evil.com' })
  assert.equal(badHost.statusCode, 403)

  const badSite = await callRoute(routes, '/dsh-rpa/dashboard.json', 'GET', { 'sec-fetch-site': 'cross-site' })
  assert.equal(badSite.statusCode, 403)

  const badOrigin = await callRoute(routes, '/dsh-rpa/rpc', 'POST', { origin: 'https://attacker.example' }, { method: 'GET', path: '/api/v1/health' })
  assert.equal(badOrigin.statusCode, 403)

  const nullOrigin = await callRoute(routes, '/dsh-rpa/rpc', 'POST', { origin: 'null' }, { method: 'GET', path: '/api/v1/health' })
  assert.equal(nullOrigin.statusCode, 403, 'Origin: null (sandboxed iframe CSRF) must be rejected')

  const okDesktopOrigin = await callRoute(routes, '/dsh-rpa/rpc', 'POST', { origin: 'dsh-app://app' }, { method: 'GET', path: '/api/v1/health' })
  assert.equal(okDesktopOrigin.statusCode, 200)

  // Host fence throws -> MUST fail-closed (403)
  hostFenceMode = 'throw'
  const thrownFence = await callRoute(routes, '/dsh-rpa/dashboard.json')
  assert.equal(thrownFence.statusCode, 403)
  hostFenceMode = 'allow'

  // 4. Verify dynamic model discovery from in-process SQLite (4 built-in presets including rpa-smart)
  const models = await registeredAdapter.listModels('rpa')
  assert.ok(models.length >= 4)
  assert.ok(models.some((m) => m.id === 'rpa-text' && m.name === '反代一切-仅文本'))
  assert.ok(models.some((m) => m.id === 'rpa-files' && m.name === '反代一切-多文件'))
  assert.ok(models.some((m) => m.id === 'rpa-zip' && m.name === '反代一切-ZIP打包'))
  assert.ok(models.some((m) => m.id === 'rpa-smart' && m.name === '反代一切-智能路由'))
  const textModel = models.find((m) => m.id === 'rpa-text')
  assert.equal(textModel?.context?.contextWindow, 128000)
  assert.equal(textModel?.context?.maxOutputTokens, 16384)
  // Legacy model alias resolves transparently and exposes model context limits
  const resolvedLegacy = await registeredAdapter.resolveModel('rpa', 'web-ai-limited-files')
  assert.equal(resolvedLegacy.id, 'rpa-files')
  assert.equal(resolvedLegacy.context?.contextWindow, 128000)
  assert.equal(resolvedLegacy.context?.maxOutputTokens, 16384)

  // 4a. Updating profile context_window_estimate & max_output_tokens propagates to listModels/resolveModel immediately
  const updRes = await callRoute(routes, '/dsh-rpa/rpc', 'POST', {}, {
    method: 'POST',
    path: '/api/v1/profiles',
    body: {
      id: 'rpa-text',
      display_name: '反代一切-仅文本',
      context: { context_window_estimate: 1000000, max_output_tokens: 65536, default_mode: 'delta', protocol_format: 'json' },
    },
  })
  assert.equal(updRes.statusCode, 200)
  const modelsAfterCtx = await registeredAdapter.listModels('rpa')
  const textModelAfter = modelsAfterCtx.find((m) => m.id === 'rpa-text')
  assert.equal(textModelAfter?.context?.contextWindow, 1000000)
  assert.equal(textModelAfter?.context?.maxOutputTokens, 65536)
  const resolvedTextAfter = await registeredAdapter.resolveModel('rpa', 'rpa-text')
  assert.equal(resolvedTextAfter.context?.contextWindow, 1000000)
  assert.equal(resolvedTextAfter.context?.maxOutputTokens, 65536)
  // Restore default profile settings so subsequent tests see clean defaults
  await callRoute(routes, '/dsh-rpa/rpc', 'POST', {}, {
    method: 'POST',
    path: '/api/v1/profiles',
    body: {
      id: 'rpa-text',
      display_name: '反代一切-仅文本',
      context: { context_window_estimate: 128000, max_output_tokens: 16384, default_mode: 'delta', protocol_format: 'inherit' },
    },
  })

  // 4a2. Verify standard DSH bundle manifest metadata (icon <= 256KiB, locale zh/en, cordis.patch.yml)
  const pkgRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..')
  const pkgJson = JSON.parse(fs.readFileSync(path.join(pkgRoot, 'package.json'), 'utf8'))
  assert.equal(pkgJson.icon, './icon.png')
  assert.equal(pkgJson.dsh?.bundle?.patch, './cordis.patch.yml')
  const rootIcon = fs.readFileSync(path.join(pkgRoot, 'icon.png'))
  assert.ok(rootIcon.length > 0 && rootIcon.length <= 256 * 1024 && rootIcon[0] === 0x89 && rootIcon[1] === 0x50)
  const zhMeta = JSON.parse(fs.readFileSync(path.join(pkgRoot, 'locale', 'zh.json'), 'utf8'))
  const enMeta = JSON.parse(fs.readFileSync(path.join(pkgRoot, 'locale', 'en.json'), 'utf8'))
  assert.ok(zhMeta.meta?.title && zhMeta.meta?.description)
  assert.ok(enMeta.meta?.title === 'RPA' && enMeta.meta?.description)

  // 4b. Verify DSH background title-generation call returns instantly in 0ms without creating an RPA turn!
  const titleChunks = []
  for await (const ch of registeredAdapter.stream({
    provider: 'rpa',
    model: 'web-ai-text',
    sessionId: 'dsh-embedded-sess-1',
    tools: [],
    messages: [{ role: 'user', content: [{ type: 'text', text: 'Generate the session title from this JSON array of human messages:\n[{"seq":1,"text":"检查一下桌面文件有多少"}]' }] }],
  })) {
    titleChunks.push(ch)
  }
  const titleEnd = titleChunks.find((c) => c.type === 'block-end' && c.block.type === 'text')
  assert.ok(titleEnd && titleEnd.block.text.includes('检查一下桌面文件有多少'))
  const dashAfterTitle = JSON.parse((await callRoute(routes, '/dsh-rpa/dashboard.json')).body)
  assert.equal(dashAfterTitle.active_turns.length, 0, 'Background title call must NOT create a human relay turn!')

  // 5. Turn 1: Real DSH GenerateOptions (including noisy DSH runtime-context & <system-reminder>) -> stripped cleanly!
  const tools = [
    {
      name: 'read',
      description: 'Read a workspace file',
      parameters: {
        type: 'object',
        required: ['filePath'],
        properties: { filePath: { type: 'string' } },
      },
    },
  ]

  const stream1Promise = (async () => {
    const chunks = []
    for await (const ch of registeredAdapter.stream({
      provider: 'rpa',
      model: 'web-ai-text',
      sessionId: 'dsh-embedded-sess-1',
      tools,
      messages: [
        { role: 'user', content: [{ type: 'text', text: 'Inspect src/index.ts' }] },
        { role: 'user', content: [{ type: 'text', text: 'Current runtime context. This snapshot supersedes earlier runtime-context snapshots.\nCurrent working directory: "C:\\\\fake\\\\ws".\nCurrent DSH file policy: workspace-write.' }] },
        { role: 'user', content: [{ type: 'text', text: '<system-reminder>\nA skill is a reusable set of task-specific instructions.\n</system-reminder>' }] },
        { role: 'user', content: [{ type: 'text', text: 'Time sampled while preparing turn 1, step 1: 2026-12-04T22:00:53+08:00' }] },
      ],
    })) {
      chunks.push(ch)
    }
    return chunks
  })()

  let activeTurn1 = null
  for (let i = 0; i < 40; i++) {
    const dashRes = await callRoute(routes, '/dsh-rpa/dashboard.json')
    const dash = JSON.parse(dashRes.body)
    if (dash.active_turns?.length > 0) {
      activeTurn1 = dash.active_turns[0]
      break
    }
    await new Promise((r) => setTimeout(r, 25))
  }
  assert.ok(activeTurn1, 'Turn 1 must appear in /dsh-rpa/dashboard.json')
  assert.equal(activeTurn1.status, 'WAITING_USER_REPLY')
  assert.equal(activeTurn1.protocol_format, 'json', 'Default protocol format must be compact JSON (json)')
  // Stealth anti-ban check: neither RPA nor leaked DSH/<system-reminder> noise appears in default JSON prompt!
  assert.ok(!activeTurn1.prompt_text.toLowerCase().includes('reverse proxy'))
  assert.ok(!activeTurn1.prompt_text.includes('<<<RPA/1>>>'))
  assert.ok(!activeTurn1.prompt_text.includes('<system-reminder>'))
  assert.ok(!activeTurn1.prompt_text.includes('Current DSH file policy'))
  assert.ok(activeTurn1.prompt_text.includes('```json'))

  // Verify live protocol toggle via RPC (`json` -> `md` -> `json`) immediately rebuilds prompt!
  const swMd = await callRoute(routes, '/dsh-rpa/rpc', 'POST', {}, {
    method: 'POST',
    path: `/api/v1/sessions/${activeTurn1.session_id}/protocol-format`,
    body: { format: 'md' },
  })
  assert.equal(swMd.statusCode, 200)
  const dashMdProto = JSON.parse((await callRoute(routes, '/dsh-rpa/dashboard.json')).body)
  assert.equal(dashMdProto.active_turns[0].protocol_format, 'md')
  assert.ok(!dashMdProto.active_turns[0].prompt_text.includes('```json'))

  const swJson = await callRoute(routes, '/dsh-rpa/rpc', 'POST', {}, {
    method: 'POST',
    path: `/api/v1/sessions/${activeTurn1.session_id}/protocol-format`,
    body: { format: 'json' },
  })
  assert.equal(swJson.statusCode, 200)
  const dashJsonProto = JSON.parse((await callRoute(routes, '/dsh-rpa/dashboard.json')).body)
  assert.equal(dashJsonProto.active_turns[0].protocol_format, 'json')
  assert.ok(dashJsonProto.active_turns[0].prompt_text.includes('```json'))

  const tag1 = `${activeTurn1.session_id}/${activeTurn1.turn_number}/${activeTurn1.request_nonce}`
  const jsonReply1 = '```json\n' + JSON.stringify({
    tag: tag1,
    calls: [{ id: 'c1_1', name: 'read', args: { filePath: 'src/index.ts' } }],
  }) + '\n```'

  const sub1 = await callRoute(routes, '/dsh-rpa/rpc', 'POST', {}, {
    method: 'POST',
    path: `/api/v1/turns/${activeTurn1.turn_id}/reply`,
    body: { raw_text: jsonReply1 },
  })
  assert.equal(sub1.statusCode, 200)

  const chunks1 = await stream1Promise
  const toolEnd = chunks1.find((c) => c.type === 'block-end' && c.block.type === 'tool-call')
  assert.ok(toolEnd)
  assert.equal(toolEnd.block.name, 'read')
  assert.deepEqual(JSON.parse(toolEnd.block.arguments), { filePath: 'src/index.ts' })
  assert.equal(chunks1[chunks1.length - 1].reason.kind, 'tool-calls')

  // 6. Turn 2 (Delta): Feed tool result back -> Human pastes PLAIN NATURAL LANGUAGE reply -> kind='stop'
  const stream2Promise = (async () => {
    const chunks = []
    for await (const ch of registeredAdapter.stream({
      provider: 'rpa',
      model: 'web-ai-text',
      sessionId: 'dsh-embedded-sess-1',
      tools,
      messages: [
        { role: 'user', content: [{ type: 'text', text: 'Inspect src/index.ts' }] },
        {
          role: 'assistant',
          content: [{ type: 'tool-call', id: 'c1_1', name: 'read', arguments: '{"filePath":"src/index.ts"}' }],
        },
        {
          role: 'tool',
          source: { kind: 'tool', callId: 'c1_1', toolName: 'read' },
          content: [{ type: 'text', text: 'export const version = 1;' }],
        },
      ],
    })) {
      chunks.push(ch)
    }
    return chunks
  })()

  let activeTurn2 = null
  for (let i = 0; i < 40; i++) {
    const dash = JSON.parse((await callRoute(routes, '/dsh-rpa/dashboard.json')).body)
    const hit = (dash.active_turns || []).find((x) => x.turn_number === 2)
    if (hit) {
      activeTurn2 = hit
      break
    }
    await new Promise((r) => setTimeout(r, 25))
  }
  assert.ok(activeTurn2)
  assert.equal(activeTurn2.sync_mode, 'delta')

  const sub2 = await callRoute(routes, '/dsh-rpa/rpc', 'POST', {}, {
    method: 'POST',
    path: `/api/v1/turns/${activeTurn2.turn_id}/reply`,
    body: { raw_text: 'src/index.ts 导出了常量 version = 1。' },
  })
  assert.equal(sub2.statusCode, 200)

  const chunks2 = await stream2Promise
  const textEnd = chunks2.find((c) => c.type === 'block-end' && c.block.type === 'text')
  assert.equal(textEnd.block.text, 'src/index.ts 导出了常量 version = 1。')
  assert.equal(chunks2[chunks2.length - 1].reason.kind, 'stop')

  // 7. Turn 3: AbortSignal cancels in-process pollTurnAsync instantly (< 500 ms, ZERO fake tokens)
  const abortCtrl = new AbortController()
  const stream3Promise = (async () => {
    const chunks = []
    for await (const ch of registeredAdapter.stream({
      provider: 'rpa',
      model: 'web-ai-text',
      sessionId: 'dsh-embedded-sess-1',
      signal: abortCtrl.signal,
      messages: [{ role: 'user', content: [{ type: 'text', text: 'Long wait to cancel' }] }],
    })) {
      chunks.push(ch)
    }
    return chunks
  })()

  let activeTurn3 = null
  for (let i = 0; i < 40; i++) {
    const dash = JSON.parse((await callRoute(routes, '/dsh-rpa/dashboard.json')).body)
    const hit = (dash.active_turns || []).find((x) => x.turn_number === 3)
    if (hit) {
      activeTurn3 = hit
      break
    }
    await new Promise((r) => setTimeout(r, 25))
  }
  assert.ok(activeTurn3)
  const tCancelStart = Date.now()
  abortCtrl.abort(new Error('User clicked Stop in DSH'))
  const chunks3 = await stream3Promise
  const cancelElapsedMs = Date.now() - tCancelStart
  assert.ok(cancelElapsedMs < 1000, `Cancel should wake pollTurnAsync quickly, took ${cancelElapsedMs}ms`)
  assert.equal(chunks3.length, 1)
  assert.equal(chunks3[0].type, 'finish')
  assert.equal(chunks3[0].reason.kind, 'aborted')

  // 8. Market-safe cordis.patch.yml install & uninstall verifies rpa_core.node + embedded UI bundle + stale file pruning
  const fakeProfile = path.join(tmpDataDir, 'fake-dsh-profile')
  fs.mkdirSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa', 'dist'), { recursive: true })
  fs.writeFileSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa', 'dist', 'stale.d.ts'), 'export {}\n', 'utf8')
  fs.writeFileSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa', 'dist', 'rpa_core.node.old-12345'), 'stale', 'utf8')
  fs.writeFileSync(path.join(fakeProfile, 'cordis.patch.yml'), '# user patch layer\n[]\n', 'utf8')
  execFileSync(process.execPath, [path.join(adapterRoot, 'scripts', 'install-dsh-desktop.mjs'), '--profile-dir', fakeProfile])
  assert.ok(fs.existsSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa', 'dist', 'index.js')))
  assert.ok(fs.existsSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa', 'dist', 'rpa_core.node')))
  assert.ok(fs.existsSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa', 'dist', 'ui', 'widget.js')))
  assert.ok(fs.existsSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa', 'dist', 'ui', 'widget.css')))
  assert.ok(fs.existsSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa', 'dist', 'ui', 'icon.png')))
  assert.ok(!fs.existsSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa', 'dist', 'stale.d.ts')), 'Stale .d.ts must be pruned')
  assert.ok(!fs.existsSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa', 'dist', 'rpa_core.node.old-12345')), 'Stale .old-* DLL copies must be pruned')

  execFileSync(process.execPath, [path.join(adapterRoot, 'scripts', 'uninstall-dsh-desktop.mjs'), '--profile-dir', fakeProfile])
  assert.ok(!fs.existsSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa')))

  // 9. Defensive tool-result content block extraction preserves output instead of dropping to empty string
  const translated = serializeDshOptionsToRpaRequest(
    {
      provider: 'rpa',
      model: 'rpa-text',
      sessionId: 'fallback-tool-result',
      messages: [
        { role: 'user', content: [{ type: 'text', text: 'check' }] },
        { role: 'tool', source: { callId: 'c1_1', toolName: 'read' }, content: [{ type: 'tool-result', content: [{ type: 'text', text: 'FILE_OK_42' }] }] },
      ],
    },
    tmpDataDir,
  )
  assert.equal(translated.messages[1].content, 'FILE_OK_42')

  // 10. Anti-ban hygiene on artifact translation & UI widget regression checks
  const artResult = rpaTurnToDshChunks({
    turn_id: 's_1_t1_abc',
    session_id: 's_1',
    turn_number: 1,
    request_nonce: 'r_1',
    status: 'READY',
    prompt_text: 'test',
    parsed_response: { type: 'final', message: 'Built report.' },
    artifacts: {
      artifacts: [
        {
          id: 'a1',
          relative_path: 'report.txt',
          isolated_path: 'C:/tmp/report.txt',
          mime: 'text/plain',
          size_bytes: 12,
          sha256: 'deadbeef',
        },
      ],
    },
  })
  const artText = artResult.chunks.find((c) => c.type === 'block-end' && c.block.type === 'text')?.block.text || ''
  assert.ok(artText.includes('[Local Artifacts]'))
  assert.ok(!artText.includes('[RPA'), 'Artifact summary must not leak RPA keyword into chat history')
  assert.ok(okJs.body.includes('art.missing_declared'), 'widget.js must read missing_declared from C++ ArtifactScanResult')
  assert.ok(!okJs.body.includes('/"tag"\\s*:\\s*"[^"]*"/g'), 'widget.js fix-tag-submit must not globally replace tag inside file payloads')
})

test('Smart Route (rpa-smart): DSH host reuse, read-only recon, NL protocol translation, mechanical exec, circuit breaker & OpenAI-compat', async (t) => {
  const tmpDataDir = fs.mkdtempSync(path.join(os.tmpdir(), 'rpa-dsh-smart-'))
  const cleanupFns = []

  t.after(() => {
    for (const fn of cleanupFns.reverse()) {
      try { fn() } catch { /* ignore */ }
    }
    try { fs.rmSync(tmpDataDir, { recursive: true, force: true }) } catch { /* ignore */ }
  })

  const deferredInjects = []
  const routes = new Map()
  let registeredAdapter = null
  const smallModelCalls = []

  const mockRoot = {
    on() { return () => {} },
    inject(deps, cb) { deferredInjects.push({ deps, cb }); return () => {} },
    effect(fn) { const c = fn(); if (typeof c === 'function') cleanupFns.push(c); return () => {} },
    logger: { info() {}, warn() {}, error() {} },
  }

  apply(mockRoot, { providerId: 'rpa', dataDir: tmpDataDir, pollIntervalMs: 1000 })

  const serviceCtx = {
    llm: {
      registerAdapter(_provRoutes, adapter) {
        registeredAdapter = adapter
        return () => {}
      },
      listProviders() {
        return [
          { id: 'rpa', name: '反代一切 (RPA)' },
          { id: 'deepseek-official', name: 'DeepSeek' },
        ]
      },
      async listModels(provider) {
        if (provider === 'deepseek-official') {
          return [{ provider: 'deepseek-official', id: 'deepseek-chat-flash', name: 'DeepSeek Flash' }]
        }
        return []
      },
      async *stream(opts) {
        smallModelCalls.push({
          provider: opts.provider,
          model: opts.model,
          system: opts.system || '',
          toolNames: (opts.tools || []).map((x) => x.name),
          msgCount: (opts.messages || []).length,
        })
        const sys = opts.system || ''

        // 1. Connectivity ping
        if (sys.includes('Reply concisely with OK')) {
          yield { type: 'text-delta', index: 0, text: 'OK' }
          yield { type: 'usage', usage: { inputTokens: 5, outputTokens: 2, totalTokens: 7 } }
          yield { type: 'finish', reason: { kind: 'stop' } }
          return
        }

        // 2. Read-only recon scout
        if (sys.includes('READ-ONLY workspace scout')) {
          const hasToolMsg = (opts.messages || []).some((m) => m.role === 'tool')
          if (!hasToolMsg) {
            // Step 1: call read-only tool
            yield {
              type: 'block-end',
              index: 0,
              block: { type: 'tool-call', id: 'recon_1', name: 'read', arguments: '{"filePath":"src/calc.cpp"}' },
            }
            yield { type: 'usage', usage: { inputTokens: 50, outputTokens: 20, totalTokens: 70 } }
            yield { type: 'finish', reason: { kind: 'tool-calls' } }
            return
          }
          // Step 2: recon complete -> escalate to Web Large Model!
          yield { type: 'text-delta', index: 0, text: 'READY_FOR_BRAIN' }
          yield { type: 'usage', usage: { inputTokens: 80, outputTokens: 5, totalTokens: 85 } }
          yield { type: 'finish', reason: { kind: 'stop' } }
          return
        }

        // 3. Protocol translator (natural language Web Brain reply -> strict ```json calls)
        if (sys.includes('JSON protocol translator')) {
          const tagMatch = /Exact required tag:\s*"([^"]+)"/.exec(sys)
          const tag = tagMatch ? tagMatch[1] : ''
          const envelope = {
            tag,
            calls: [
              {
                id: 'c1_1',
                name: 'write',
                args: { filePath: 'src/calc.cpp', content: 'int add(int a, int b) { return a + b; }\n' },
              },
            ],
          }
          yield { type: 'text-delta', index: 0, text: '```json\n' + JSON.stringify(envelope) + '\n```' }
          yield { type: 'usage', usage: { inputTokens: 120, outputTokens: 60, totalTokens: 180 } }
          yield { type: 'finish', reason: { kind: 'stop' } }
          return
        }

        // 4. Mechanical execution loop following Web Brain's approved plan
        if (sys.includes('mechanical execution relay')) {
          const lastTool = [...(opts.messages || [])].reverse().find((m) => m.role === 'tool')
          const lastToolName = lastTool?.source?.toolName || ''
          if (lastToolName === 'write') {
            yield {
              type: 'block-end',
              index: 0,
              block: { type: 'tool-call', id: 'exec_2', name: 'run_tests', arguments: '{"filter":"calc"}' },
            }
            yield { type: 'usage', usage: { inputTokens: 100, outputTokens: 25, totalTokens: 125 } }
            yield { type: 'finish', reason: { kind: 'tool-calls' } }
            return
          }
          yield { type: 'text-delta', index: 0, text: 'PLAN_VERIFIED: 已按方案修复 src/calc.cpp 并通过 run_tests。' }
          yield { type: 'usage', usage: { inputTokens: 110, outputTokens: 30, totalTokens: 140 } }
          yield { type: 'finish', reason: { kind: 'stop' } }
          return
        }

        yield { type: 'text-delta', index: 0, text: 'OK' }
        yield { type: 'finish', reason: { kind: 'stop' } }
      },
    },
    webServer: {
      register(route) { routes.set(route.path, route); return () => routes.delete(route.path) },
      tapIndex() { return () => {} },
    },
    get(key) {
      if (key === 'workspace') return { root: tmpDataDir }
      return undefined
    },
    effect(fn) { const c = fn(); if (typeof c === 'function') cleanupFns.push(c); return () => {} },
    logger: { info() {}, warn() {}, error() {} },
  }

  for (const item of deferredInjects) item.cb(serviceCtx)

  // 1. Trust fence guards all smart routes (rejects evil host & Origin: null)
  assert.equal((await callRoute(routes, '/dsh-rpa/smart-config', 'GET', { host: 'evil.com' })).statusCode, 403)
  assert.equal((await callRoute(routes, '/dsh-rpa/smart-escalate', 'POST', { origin: 'null' }, {})).statusCode, 403)

  // 2. Host model discovery excludes `rpa` itself (self-recursion impossible)
  const modRes = await callRoute(routes, '/dsh-rpa/smart-models', 'GET')
  assert.equal(modRes.statusCode, 200)
  const discovered = JSON.parse(modRes.body).models
  assert.equal(discovered.length, 1)
  assert.equal(discovered[0].provider, 'deepseek-official')
  assert.equal(discovered[0].id, 'deepseek-chat-flash')

  // 3. API key masking & preservation (raw key NEVER returned in config or dashboard)
  const saveKeyRes = await callRoute(routes, '/dsh-rpa/smart-config', 'POST', {}, {
    source: 'openai',
    openaiBaseUrl: 'http://127.0.0.1:11434/v1',
    openaiModel: 'qwen2.5-coder:7b',
    openaiApiKey: 'sk-secret-key-9876543210',
  })
  assert.equal(saveKeyRes.statusCode, 200)
  assert.ok(!saveKeyRes.body.includes('sk-secret-key-9876543210'), 'Raw API key must NEVER be returned to UI')
  const savedCfg = JSON.parse(saveKeyRes.body).config
  assert.equal(savedCfg.openaiApiKeySet, true)
  assert.ok(savedCfg.openaiApiKeyMasked.includes('••••'))

  // Switch back to DSH host source & verify ping test passes
  await callRoute(routes, '/dsh-rpa/smart-config', 'POST', {}, {
    source: 'dsh',
    dshProvider: 'deepseek-official',
    dshModel: 'deepseek-chat-flash',
    maxConsecutiveErrors: 2,
  })
  const pingRes = await callRoute(routes, '/dsh-rpa/smart-test', 'POST', {}, {})
  assert.equal(pingRes.statusCode, 200)
  assert.equal(JSON.parse(pingRes.body).ok, true)

  // 4. Full 3-phase Smart Route flow on `rpa-smart`
  const tools = [
    { name: 'read', description: 'Read file', parameters: { type: 'object', required: ['filePath'], properties: { filePath: { type: 'string' } } } },
    { name: 'write', description: 'Write file', parameters: { type: 'object', required: ['filePath', 'content'], properties: { filePath: { type: 'string' }, content: { type: 'string' } } } },
    { name: 'run_tests', description: 'Run tests', parameters: { type: 'object', properties: { filter: { type: 'string' } } } },
  ]

  // Phase 1a: Recon Step 1 -> small model gets ONLY read-only tools and emits `read` with ZERO human turn!
  const reconChunks = []
  for await (const ch of registeredAdapter.stream({
    provider: 'rpa',
    model: 'rpa-smart',
    sessionId: 'smart-sess-1',
    tools,
    messages: [{ role: 'user', content: [{ type: 'text', text: '修复 src/calc.cpp 的加法 bug 并跑测试' }] }],
  })) {
    reconChunks.push(ch)
  }
  const reconCall = reconChunks.find((c) => c.type === 'block-end' && c.block.type === 'tool-call')
  assert.ok(reconCall && reconCall.block.name === 'read', 'Phase 1 must emit read-only recon tool call')
  assert.equal(reconChunks[reconChunks.length - 1].reason.kind, 'tool-calls')
  const lastReconReq = smallModelCalls.find((c) => c.system.includes('READ-ONLY workspace scout'))
  assert.deepEqual(lastReconReq.toolNames, ['read'], 'Recon must strictly strip write/run_tests tools!')
  assert.equal(JSON.parse((await callRoute(routes, '/dsh-rpa/dashboard.json')).body).active_turns.length, 0)

  // Phase 1b -> Phase 2: Tool result returns -> small model says READY_FOR_BRAIN -> escalates to Web Large Model!
  const msgsAfterRead = [
    { role: 'user', content: [{ type: 'text', text: '修复 src/calc.cpp 的加法 bug 并跑测试' }] },
    { role: 'assistant', content: [{ type: 'tool-call', id: 'recon_1', name: 'read', arguments: '{"filePath":"src/calc.cpp"}' }] },
    { role: 'tool', source: { kind: 'tool', callId: 'recon_1', toolName: 'read' }, content: [{ type: 'text', text: 'int add(int a, int b) { return a - b; }' }] },
  ]
  const webBrainPromise = (async () => {
    const out = []
    for await (const ch of registeredAdapter.stream({
      provider: 'rpa',
      model: 'rpa-smart',
      sessionId: 'smart-sess-1',
      tools,
      messages: msgsAfterRead,
    })) {
      out.push(ch)
    }
    return out
  })()

  let webTurn = null
  for (let i = 0; i < 40; i++) {
    const dash = JSON.parse((await callRoute(routes, '/dsh-rpa/dashboard.json')).body)
    if (dash.active_turns?.length > 0) {
      webTurn = dash.active_turns[0]
      break
    }
    await new Promise((r) => setTimeout(r, 25))
  }
  assert.ok(webTurn, 'After recon completes, SmartRouter MUST escalate to Web Large Model (never answer on its own)')
  assert.ok(webTurn.prompt_text.includes('return a - b'), 'Escalated Web AI prompt must include recon file contents')

  // Phase 2: Human pastes NATURAL-LANGUAGE Web Brain plan (zero ```json envelope) -> small model translates & C++ validates!
  const naturalWebPlan =
    '我已定位到 bug，是减号写错了。请把以下修复代码写入 `src/calc.cpp`，然后运行 `run_tests` 校验：\n```cpp\nint add(int a, int b) { return a + b; }\n```'
  const subNat = await callRoute(routes, '/dsh-rpa/rpc', 'POST', {}, {
    method: 'POST',
    path: `/api/v1/turns/${webTurn.turn_id}/reply`,
    body: { raw_text: naturalWebPlan },
  })
  assert.equal(subNat.statusCode, 200)
  const subNatJson = JSON.parse(subNat.body)
  assert.equal(subNatJson.ok, true)
  assert.equal(subNatJson.smart_translated, true)

  const webBrainChunks = await webBrainPromise
  const writeCall = webBrainChunks.find((c) => c.type === 'block-end' && c.block.type === 'tool-call')
  assert.ok(writeCall && writeCall.block.name === 'write', 'Translated Web AI reply must dispatch write tool call')

  // Phase 3a: Mechanical execution loop automatically runs remaining `run_tests` step from Web Brain's plan!
  const msgsAfterWrite = [
    ...msgsAfterRead,
    { role: 'assistant', content: [{ type: 'tool-call', id: 'c1_1', name: 'write', arguments: writeCall.block.arguments }] },
    { role: 'tool', source: { kind: 'tool', callId: 'c1_1', toolName: 'write' }, content: [{ type: 'text', text: 'Wrote src/calc.cpp' }] },
  ]
  const exec1Chunks = []
  for await (const ch of registeredAdapter.stream({
    provider: 'rpa',
    model: 'rpa-smart',
    sessionId: 'smart-sess-1',
    tools,
    messages: msgsAfterWrite,
  })) {
    exec1Chunks.push(ch)
  }
  const testCall = exec1Chunks.find((c) => c.type === 'block-end' && c.block.type === 'tool-call')
  assert.ok(testCall && testCall.block.name === 'run_tests', 'Phase 3 must automatically execute remaining planned run_tests step')

  // Phase 3b: Tests pass -> PLAN_VERIFIED completes cleanly!
  const msgsAfterTest = [
    ...msgsAfterWrite,
    { role: 'assistant', content: [{ type: 'tool-call', id: 'exec_2', name: 'run_tests', arguments: testCall.block.arguments }] },
    { role: 'tool', source: { kind: 'tool', callId: 'exec_2', toolName: 'run_tests' }, content: [{ type: 'text', text: 'All tests passed (1/1)' }] },
  ]
  const exec2Chunks = []
  for await (const ch of registeredAdapter.stream({
    provider: 'rpa',
    model: 'rpa-smart',
    sessionId: 'smart-sess-1',
    tools,
    messages: msgsAfterTest,
  })) {
    exec2Chunks.push(ch)
  }
  const finalEnd = exec2Chunks.find((c) => c.type === 'block-end' && c.block.type === 'text')
  assert.ok(finalEnd && finalEnd.block.text.includes('run_tests'))
  assert.equal(exec2Chunks[exec2Chunks.length - 1].reason.kind, 'stop')

  // 5. OpenAI-compatible local endpoint connectivity check (mock Ollama server)
  const mockOai = http.createServer((req, res) => {
    let body = ''
    req.on('data', (c) => { body += c })
    req.on('end', () => {
      res.writeHead(200, { 'Content-Type': 'application/json' })
      res.end(JSON.stringify({
        choices: [{ message: { role: 'assistant', content: 'OK_OLLAMA' }, finish_reason: 'stop' }],
        usage: { prompt_tokens: 4, completion_tokens: 2 },
      }))
    })
  })
  await new Promise((resolve) => mockOai.listen(0, '127.0.0.1', resolve))
  cleanupFns.push(() => mockOai.close())
  const oaiPort = mockOai.address().port

  const oaiTestRes = await callRoute(routes, '/dsh-rpa/smart-test', 'POST', {}, {
    source: 'openai',
    openaiBaseUrl: `http://127.0.0.1:${oaiPort}/v1`,
    openaiModel: 'qwen2.5-coder:7b',
  })
  assert.equal(oaiTestRes.statusCode, 200)
  const oaiJson = JSON.parse(oaiTestRes.body)
  assert.equal(oaiJson.ok, true)
  assert.equal(oaiJson.replyPreview, 'OK_OLLAMA')

  // 6. Error circuit-breaker + one-click manual escalation guardrails
  await callRoute(routes, '/dsh-rpa/smart-config', 'POST', {}, {
    source: 'dsh',
    dshProvider: 'deepseek-official',
    dshModel: 'deepseek-chat-flash',
    maxConsecutiveErrors: 1,
  })
  // Trigger a fresh session where Web Brain gives a plan, then tool fails once -> circuit breaker immediately escalates back to Web Brain!
  const breakerTurnPromise = (async () => {
    const out = []
    for await (const ch of registeredAdapter.stream({
      provider: 'rpa',
      model: 'rpa-smart',
      sessionId: 'smart-breaker-sess',
      tools,
      messages: [
        { role: 'user', content: [{ type: 'text', text: '修复编译失败' }] },
        { role: 'assistant', content: [{ type: 'tool-call', id: 'recon_b', name: 'read', arguments: '{"filePath":"a.cpp"}' }] },
        { role: 'tool', source: { kind: 'tool', callId: 'recon_b', toolName: 'read' }, content: [{ type: 'text', text: 'broken code' }] },
      ],
    })) {
      out.push(ch)
    }
    return out
  })()

  let bTurn1 = null
  for (let i = 0; i < 40; i++) {
    const dash = JSON.parse((await callRoute(routes, '/dsh-rpa/dashboard.json')).body)
    const hit = (dash.active_turns || []).find((x) => x.prompt_text.includes('broken code'))
    if (hit) { bTurn1 = hit; break }
    await new Promise((r) => setTimeout(r, 25))
  }
  assert.ok(bTurn1)
  const bTag1 = `${bTurn1.session_id}/${bTurn1.turn_number}/${bTurn1.request_nonce}`
  const callsBeforeMdDirect = smallModelCalls.length
  // Submit a native Markdown protocol reply under `rpa-smart` -> MUST bypass small-model translator (0ms C++ direct)!
  const mdDirectRes = await callRoute(routes, '/dsh-rpa/rpc', 'POST', {}, {
    method: 'POST',
    path: `/api/v1/turns/${bTurn1.turn_id}/reply`,
    body: { raw_text: `编号：${bTag1}\n\n### 步骤 cb_1：write\n- filePath: a.cpp\n#### content\n\`\`\`cpp\nbad();\n\`\`\`\n` },
  })
  assert.equal(mdDirectRes.statusCode, 200)
  assert.equal(smallModelCalls.length, callsBeforeMdDirect, 'Native MD protocol reply in rpa-smart must go straight to C++ without invoking small-model translator')
  await breakerTurnPromise

  // Now tool fails (`isError: true`) -> with maxConsecutiveErrors=1, circuit breaker MUST trip & escalate to Web Brain (NOT call small model)!
  const callsBeforeBreaker = smallModelCalls.length
  const breakerEscPromise = (async () => {
    const out = []
    for await (const ch of registeredAdapter.stream({
      provider: 'rpa',
      model: 'rpa-smart',
      sessionId: 'smart-breaker-sess',
      tools,
      messages: [
        { role: 'user', content: [{ type: 'text', text: '修复编译失败' }] },
        { role: 'assistant', content: [{ type: 'tool-call', id: 'cb_1', name: 'write', arguments: '{"filePath":"a.cpp","content":"bad();"}' }] },
        { role: 'tool', source: { kind: 'tool', callId: 'cb_1', toolName: 'write' }, isError: true, content: [{ type: 'text', text: 'Compile error C2065' }] },
      ],
    })) {
      out.push(ch)
    }
    return out
  })()

  let bTurn2 = null
  for (let i = 0; i < 40; i++) {
    const dash = JSON.parse((await callRoute(routes, '/dsh-rpa/dashboard.json')).body)
    const hit = (dash.active_turns || []).find((x) => x.turn_id !== bTurn1.turn_id && x.prompt_text.includes('C2065'))
    if (hit) { bTurn2 = hit; break }
    await new Promise((r) => setTimeout(r, 25))
  }
  assert.ok(bTurn2, 'Consecutive error circuit breaker MUST escalate immediately to Web Large Model')
  assert.equal(smallModelCalls.length, callsBeforeBreaker, 'Circuit breaker must NOT waste a small model call after tripping')
  // Verify escalation reason appears in dashboard smart snapshot
  const dashBreaker = JSON.parse((await callRoute(routes, '/dsh-rpa/dashboard.json')).body)
  assert.ok(dashBreaker.smart.activeSessions.some((s) => s.escalationReason.includes('熔断')))
  // Cancel cleanly so promise exits
  await callRoute(routes, '/dsh-rpa/rpc', 'POST', {}, {
    method: 'POST',
    path: `/api/v1/turns/${bTurn2.turn_id}/cancel`,
    body: { reason: 'test cleanup' },
  })
  await breakerEscPromise
})

test('v0.1.1 bug-fix regressions: duplicate addon require, /%70oll guard, fenced JSON, translate, OpenAI HTTP 200 error & YAML patch', async (t) => {
  // 1. Duplicate require() of rpa_core.node under different Windows path casing MUST NOT abort Node/Electron!
  const req = createRequire(import.meta.url)
  const addonAbs = path.join(adapterRoot, 'dist', 'rpa_core.node')
  if (fs.existsSync(addonAbs)) {
    const upperDrive = addonAbs.replace(/^([a-z]):/, (_m, d) => `${d.toUpperCase()}:`)
    const lowerDrive = addonAbs.replace(/^([A-Z]):/, (_m, d) => `${d.toLowerCase()}:`)
    const mod1 = req(upperDrive)
    const mod2 = req(lowerDrive)
    assert.equal(mod1.version(), '0.1.1')
    assert.equal(mod2.version(), '0.1.1')
  }

  // 2. extractFirstJsonBlock MUST NOT truncate on nested ```bash inside JSON string values!
  const nestedTranslated = [
    '```json',
    '{"tag":"s_1/1/r_1","calls":[{"id":"c1_1","name":"write","args":{"filePath":"README.md","content":"Example:\\n```bash\\nnpm test\\n```\\n"}}]}',
    '```',
  ].join('\n')
  const extractedJson = extractFirstJsonBlock(nestedTranslated)
  assert.ok(extractedJson)
  const parsedNested = JSON.parse(extractedJson)
  assert.equal(parsedNested.calls[0].args.filePath, 'README.md')
  assert.ok(parsedNested.calls[0].args.content.includes('```bash\nnpm test\n```'))

  // 3. hasExplicitProtocolEnvelope MUST NOT false-positive on "tag":"v1.2.3" inside code blocks or config JSON!
  assert.equal(
    hasExplicitProtocolEnvelope('请写入 config.json：\n```json\n{"name":"app","tag":"v1.2.3"}\n```'),
    false,
  )
  assert.equal(
    hasExplicitProtocolEnvelope('Write deploy.ts:\n```ts\nconst x = { "tag": "v1.2.3" }\n```'),
    false,
  )
  assert.equal(
    hasExplicitProtocolEnvelope('编号：s_ab12/3/r_cd34\n\n### 步骤 1：read\n- filePath: a.ts\n'),
    true,
  )
  assert.equal(
    hasExplicitProtocolEnvelope('```json\n{"tag":"s_ab12/3/r_cd34","calls":[{"id":"c3_1","name":"read","args":{"filePath":"a.ts"}}]}\n```'),
    true,
  )
  assert.equal(
    hasExplicitProtocolEnvelope('\\`\\`\\`json\\\n{\\\"tag\\\":\\\"s_ab12/3/r_cd34\\\",\\\"calls\\\":[{\\\"id\\\":\\\"c3_1\\\",\\\"name\\\":\\\"read\\\",\\\"args\\\":{\\\"filePath\\\":\\\"a.ts\\\"}}]}\\\n\\`\\`\\`'),
    true,
    'Markdown-escaped rich-text copied JSON envelope must route directly to C++ instead of small-model translator',
  )

  // 4. translate.ts: multi-block user message with <system-reminder> + real prompt, developer role skipped, content: null safe!
  const translatedReq = serializeDshOptionsToRpaRequest(
    {
      model: 'rpa-text',
      sessionId: 'sess-trans-011',
      messages: [
        { role: 'developer', content: [{ type: 'text', text: 'INTERNAL_DEV_PROMPT_DO_NOT_LEAK' }] },
        {
          role: 'user',
          content: [
            { type: 'text', text: '<system-reminder>Internal DSH skill reminder</system-reminder>' },
            { type: 'text', text: 'Current runtime context.\nCurrent working directory: "C:\\proj\\demo"' },
            { type: 'text', text: '请帮我修复 main.cpp 的编译错误' },
          ],
        },
        { role: 'assistant', content: null },
      ],
      tools: [],
    },
    'C:\\fallback',
  )
  assert.equal(translatedReq.workspace_root, 'C:\\proj\\demo')
  assert.equal(translatedReq.messages.length, 2)
  assert.equal(translatedReq.messages[0].content, '请帮我修复 main.cpp 的编译错误')
  assert.ok(!JSON.stringify(translatedReq).includes('INTERNAL_DEV_PROMPT_DO_NOT_LEAK'))
  assert.ok(!JSON.stringify(translatedReq).includes('system-reminder'))

  // 5. cordis-patch-util.mjs: preserves agent-default-model inside markers, preserves merged - insert: siblings, handles reordered keys & bare []!
  const messyPatch = [
    '[]',
    '# BEGIN dsh-rpa (managed by ReverseProxyAll)',
    '- insert:',
    '    - name: \'./local-plugins/dsh-rpa/dist/index.js\'',
    '      id: dsh-rpa',
    '    - id: market-foo',
    '      name: \'market-foo\'',
    '- update:',
    '    id: agent-default-model',
    '    config:',
    '      model: web-ai-text',
    '# END dsh-rpa',
  ].join('\n')
  const reinstalled = buildInstalledPatch(messyPatch)
  assert.ok(reinstalled.includes('id: market-foo'), 'Sibling plugin in merged - insert: must be preserved')
  assert.ok(reinstalled.includes('id: agent-default-model'), 'DSH agent-default-model inside markers must be preserved')
  assert.ok(reinstalled.includes('model: rpa-text'), 'Legacy model ID should auto-upgrade')
  assert.ok(!/^(\[\])$/m.test(reinstalled), 'Standalone [] must be stripped when real entries exist')
  assert.equal((reinstalled.match(/id:\s*dsh-rpa/g) || []).length, 1, 'dsh-rpa must appear exactly once')

  const uninstalled = buildUninstalledPatch(reinstalled)
  assert.ok(!uninstalled.includes('dsh-rpa'), 'dsh-rpa entry must be removed on uninstall')
  assert.ok(uninstalled.includes('id: market-foo'), 'Sibling plugin must survive uninstall')
  assert.ok(uninstalled.includes('id: agent-default-model'), 'agent-default-model must survive uninstall')

  // 6. Embedded routes: /%70oll URL-encoded bypass & null body -> 400, HTTP 200 OpenAI error body -> ok: false!
  const tmpData = fs.mkdtempSync(path.join(os.tmpdir(), 'rpa-dsh-reg011-'))
  const cleanupFns = []
  t.after(() => {
    for (const fn of cleanupFns.reverse()) {
      try { fn() } catch { /* ignore */ }
    }
    fs.rmSync(tmpData, { recursive: true, force: true })
  })

  const routes = new Map()
  const mockCtx = {
    logger: { info() {}, warn() {}, error() {} },
    llm: {
      registerAdapter: () => () => {},
      listProviders: () => [],
      listModels: async () => [],
      stream: async function* () {},
    },
    webServer: {
      register(entry) {
        routes.set(entry.path, entry)
        return () => routes.delete(entry.path)
      },
    },
    effect(fn) {
      const dispose = fn()
      if (typeof dispose === 'function') cleanupFns.push(dispose)
    },
  }
  apply(mockCtx, { dataDir: tmpData, pollIntervalMs: 100 })

  const encodedPollRes = await callRoute(routes, '/dsh-rpa/rpc', 'POST', {}, {
    method: 'GET',
    path: '/api/v1/host/turns/t_1/%70oll?waitMs=25000',
  })
  assert.equal(encodedPollRes.statusCode, 400, 'URL-encoded /%70oll must be blocked on UI RPC')

  const nullBodyRes = await callRoute(routes, '/dsh-rpa/smart-config', 'POST', {}, null)
  assert.equal(nullBodyRes.statusCode, 400, 'JSON null body must return 400 instead of 500')

  const badOaiSrv = http.createServer((req, res) => {
    req.resume()
    req.on('end', () => {
      res.writeHead(200, { 'Content-Type': 'application/json' })
      res.end(JSON.stringify({ error: { message: 'Invalid API key' } }))
    })
  })
  await new Promise((resolve) => badOaiSrv.listen(0, '127.0.0.1', resolve))
  cleanupFns.push(() => badOaiSrv.close())
  const badOaiPort = badOaiSrv.address().port

  const badOaiTest = await callRoute(routes, '/dsh-rpa/smart-test', 'POST', {}, {
    source: 'openai',
    openaiBaseUrl: `http://127.0.0.1:${badOaiPort}/v1`,
    openaiModel: 'gpt-4o-mini',
  })
  assert.equal(badOaiTest.statusCode, 200)
  const badOaiJson = JSON.parse(badOaiTest.body)
  assert.equal(badOaiJson.ok, false, 'HTTP 200 JSON error body must NOT be reported as ok: true')
  assert.ok(String(badOaiJson.error || '').includes('Invalid API key'))

  // 7. Model contextWindow & maxOutputTokens customization propagates live from SQLite to DSH listModels / resolveModel!
  const updProfRes = await callRoute(routes, '/dsh-rpa/rpc', 'POST', {}, {
    method: 'POST',
    path: '/api/v1/profiles',
    body: {
      id: 'rpa-text',
      display_name: '反代一切-仅文本',
      input: { mode: 'plain_text', max_files: 5, text_batch_max_chars: 80000 },
      context: { default_mode: 'delta', allow_checkpoint: true, context_window_estimate: 2000000, max_output_tokens: 65536 },
      protocol: { format: 'json' },
    },
  })
  assert.equal(updProfRes.statusCode, 200)
  const modelsViaRpc = JSON.parse((await callRoute(routes, '/dsh-rpa/rpc', 'POST', {}, { method: 'GET', path: '/api/v1/models' })).body)
  const rpaTextModel = modelsViaRpc.models.find((m) => m.id === 'rpa-text')
  assert.equal(rpaTextModel.context_window, 2000000)
  assert.equal(rpaTextModel.max_output_tokens, 65536)
})
