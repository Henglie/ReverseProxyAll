import test from 'node:test'
import assert from 'node:assert/strict'
import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import { EventEmitter } from 'node:events'
import { execFileSync } from 'node:child_process'
import { fileURLToPath } from 'node:url'

import { apply, name as pluginName, serializeDshOptionsToRpaRequest } from '../dist/index.js'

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
  assert.ok(routes.has('/dsh-rpa/dashboard.json'))
  assert.ok(routes.has('/dsh-rpa/rpc'))
  assert.ok(tapIndexFn('<html><body></body></html>').includes('/dsh-rpa/widget.js'))

  // 3. Verify fail-closed trust fence security
  const okJs = await callRoute(routes, '/dsh-rpa/widget.js')
  assert.equal(okJs.statusCode, 200)
  assert.ok(okJs.body.includes('__RPA_DSH_WIDGET_MOUNTED__'))

  const badHost = await callRoute(routes, '/dsh-rpa/dashboard.json', 'GET', { host: 'evil.com' })
  assert.equal(badHost.statusCode, 403)

  const badSite = await callRoute(routes, '/dsh-rpa/dashboard.json', 'GET', { 'sec-fetch-site': 'cross-site' })
  assert.equal(badSite.statusCode, 403)

  const badOrigin = await callRoute(routes, '/dsh-rpa/rpc', 'POST', { origin: 'https://attacker.example' }, { method: 'GET', path: '/api/v1/health' })
  assert.equal(badOrigin.statusCode, 403)

  const okDesktopOrigin = await callRoute(routes, '/dsh-rpa/rpc', 'POST', { origin: 'dsh-app://app' }, { method: 'GET', path: '/api/v1/health' })
  assert.equal(okDesktopOrigin.statusCode, 200)

  // Host fence throws -> MUST fail-closed (403)
  hostFenceMode = 'throw'
  const thrownFence = await callRoute(routes, '/dsh-rpa/dashboard.json')
  assert.equal(thrownFence.statusCode, 403)
  hostFenceMode = 'allow'

  // 4. Verify dynamic model discovery from in-process SQLite (new rpa-text / rpa-files / rpa-zip names)
  const models = await registeredAdapter.listModels('rpa')
  assert.ok(models.length >= 3)
  assert.ok(models.some((m) => m.id === 'rpa-text' && m.name === '反代一切-仅文本'))
  assert.ok(models.some((m) => m.id === 'rpa-files' && m.name === '反代一切-多文件'))
  assert.ok(models.some((m) => m.id === 'rpa-zip' && m.name === '反代一切-ZIP打包'))
  // Legacy model alias resolves transparently
  const resolvedLegacy = await registeredAdapter.resolveModel('rpa', 'web-ai-limited-files')
  assert.equal(resolvedLegacy.id, 'rpa-files')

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
  // Stealth anti-ban check: neither RPA nor leaked DSH/<system-reminder> noise appears in prompt!
  assert.ok(!activeTurn1.prompt_text.toLowerCase().includes('reverse proxy'))
  assert.ok(!activeTurn1.prompt_text.includes('<<<RPA/1>>>'))
  assert.ok(!activeTurn1.prompt_text.includes('<system-reminder>'))
  assert.ok(!activeTurn1.prompt_text.includes('Current DSH file policy'))

  const tag1 = `${activeTurn1.session_id}/${activeTurn1.turn_number}/${activeTurn1.request_nonce}`
  const compactReply1 = '```json\n' + JSON.stringify({
    tag: tag1,
    calls: [{ id: 'c1_1', name: 'read', args: { filePath: 'src/index.ts' } }],
  }) + '\n```'

  const sub1 = await callRoute(routes, '/dsh-rpa/rpc', 'POST', {}, {
    method: 'POST',
    path: `/api/v1/turns/${activeTurn1.turn_id}/reply`,
    body: { raw_text: compactReply1 },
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

  // 8. Market-safe cordis.patch.yml install & uninstall verifies rpa_core.node + embedded UI bundle
  const fakeProfile = path.join(tmpDataDir, 'fake-dsh-profile')
  fs.mkdirSync(fakeProfile, { recursive: true })
  fs.writeFileSync(path.join(fakeProfile, 'cordis.patch.yml'), '# user patch layer\n[]\n', 'utf8')
  execFileSync(process.execPath, [path.join(adapterRoot, 'scripts', 'install-dsh-desktop.mjs'), '--profile-dir', fakeProfile])
  assert.ok(fs.existsSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa', 'dist', 'index.js')))
  assert.ok(fs.existsSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa', 'dist', 'rpa_core.node')))
  assert.ok(fs.existsSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa', 'dist', 'ui', 'widget.js')))
  assert.ok(fs.existsSync(path.join(fakeProfile, 'local-plugins', 'dsh-rpa', 'dist', 'ui', 'widget.css')))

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
})
