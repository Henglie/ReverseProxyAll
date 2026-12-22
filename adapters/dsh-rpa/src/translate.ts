import type { ContentBlock, GenerateOptions, RequestMessage, StreamChunk } from './dsh-types.js'
import type { RpaTurnPayload } from './client.js'

const READ_ONLY_TOOL_NAMES = new Set([
  'read',
  'read_file',
  'glob',
  'grep',
  'list',
  'ls',
  'find',
  'search',
  'view',
  'read_image',
])

function extractTextAndMeta(
  msg: RequestMessage,
  sanitizeUserBlocks = false,
): {
  text: string
  toolCalls: Array<{ id: string; name: string; arguments: string }>
  attachedFiles: string[]
  attachedImages: string[]
  detectedCwd?: string
} {
  if (typeof msg.content === 'string') {
    if (sanitizeUserBlocks) {
      const san = sanitizeHostInjectedUserText(msg.content)
      return {
        text: san.keep ? san.cleaned : '',
        toolCalls: [],
        attachedFiles: [],
        attachedImages: [],
        detectedCwd: san.detectedCwd,
      }
    }
    return { text: msg.content, toolCalls: [], attachedFiles: [], attachedImages: [] }
  }
  if (!Array.isArray(msg.content)) {
    return { text: '', toolCalls: [], attachedFiles: [], attachedImages: [] }
  }
  const parts: string[] = []
  const toolCalls: Array<{ id: string; name: string; arguments: string }> = []
  const attachedFiles: string[] = []
  const attachedImages: string[] = []
  let detectedCwd: string | undefined

  for (const raw of msg.content) {
    const block = raw as ContentBlock & Record<string, unknown>
    if (!block || typeof block !== 'object') continue
    if (block.type === 'text' && typeof block.text === 'string') {
      if (sanitizeUserBlocks) {
        const san = sanitizeHostInjectedUserText(block.text)
        if (san.detectedCwd) detectedCwd = san.detectedCwd
        if (san.keep) parts.push(san.cleaned)
      } else {
        parts.push(block.text)
      }
    } else if (block.type === 'reasoning' && typeof block.text === 'string') {
      parts.push(`[Reasoning]\n${block.text}`)
    } else if (block.type === 'tool-call') {
      toolCalls.push({
        id: String(block.id ?? ''),
        name: String(block.name ?? ''),
        arguments: typeof block.arguments === 'string' ? block.arguments : JSON.stringify(block.arguments ?? {}),
      })
    } else if (block.type === 'tool-result') {
      // Defensive fallback if any host/adapter embeds tool output inside a tool-result content block.
      const c = block.content
      if (typeof c === 'string') {
        parts.push(c)
      } else if (Array.isArray(c)) {
        for (const inner of c) {
          if (inner && typeof inner === 'object' && (inner as Record<string, unknown>).type === 'text'
              && typeof (inner as Record<string, unknown>).text === 'string') {
            parts.push((inner as Record<string, unknown>).text as string)
          }
        }
      } else if (typeof block.text === 'string') {
        parts.push(block.text)
      }
    } else if (block.type === 'file') {
      const att = block.attachment as Record<string, unknown> | undefined
      const label = String(att?.name ?? att?.id ?? 'file')
      attachedFiles.push(label)
      parts.push(`[Attached file reference: ${label}]`)
    } else if (block.type === 'image') {
      const att = block.attachment as Record<string, unknown> | undefined
      const label = String(att?.id ?? 'image')
      attachedImages.push(label)
      parts.push(`[Attached image reference: ${label}]`)
    }
  }

  return {
    text: parts.join('\n'),
    toolCalls,
    attachedFiles,
    attachedImages,
    detectedCwd,
  }
}

function sanitizeHostInjectedUserText(text: string): { keep: boolean; cleaned: string; detectedCwd?: string } {
  const t = text.trim()
  if (!t) return { keep: false, cleaned: '' }

  // Strip DSH internal runtime context snapshot (keep only working directory path, never leak DSH/Harness terms).
  if (t.startsWith('Current runtime context.')) {
    const m = /Current working directory:\s*"([^"]+)"/.exec(t)
    const cwd = m ? m[1] : undefined
    return {
      keep: false,
      cleaned: '',
      detectedCwd: cwd,
    }
  }

  // Strip DSH internal <system-reminder> skill dumps & per-turn clock telemetry.
  if (t.startsWith('<system-reminder>') || t.startsWith('Time sampled while preparing turn')) {
    return { keep: false, cleaned: '' }
  }

  return { keep: true, cleaned: text }
}

export function serializeDshOptionsToRpaRequest(
  options: GenerateOptions,
  workspaceRoot: string,
): Record<string, unknown> {
  // Keep outbound prompt stealth & compact: do NOT forward bulky host system prompts
  // mentioning "DeepSeek Harness", "DSH", or "Agent" to external web AIs.
  let effectiveWorkspace = workspaceRoot

  const messages: Record<string, unknown>[] = []
  for (const msg of options.messages ?? []) {
    if (!msg || typeof msg !== 'object') continue
    if (msg.role === 'system' || msg.role === 'developer') {
      continue
    }
    const extracted = extractTextAndMeta(msg, msg.role === 'user')
    if (extracted.detectedCwd) effectiveWorkspace = extracted.detectedCwd
    if (
      msg.role === 'user' &&
      !extracted.text.trim() &&
      extracted.attachedFiles.length === 0 &&
      extracted.attachedImages.length === 0
    ) {
      continue
    }
    const source = msg.source ?? {}
    const entry: Record<string, unknown> = {
      role: msg.role,
      content: extracted.text,
    }
    if (msg.role === 'tool' && typeof source.callId === 'string') {
      entry.tool_call_id = source.callId
    }
    if (typeof source.toolName === 'string') {
      entry.tool_name = source.toolName
    }
    if (msg.isError === true) {
      entry.is_error = true
    }
    if (extracted.toolCalls.length > 0) {
      entry.tool_calls = extracted.toolCalls
    }
    if (extracted.attachedFiles.length > 0) {
      entry.attached_files = extracted.attachedFiles
    }
    if (extracted.attachedImages.length > 0) {
      entry.attached_images = extracted.attachedImages
    }
    messages.push(entry)
  }

  const tools = (options.tools ?? []).map((t) => ({
    name: t.name,
    description: t.description ?? '',
    parameters: t.parameters ?? { type: 'object' },
    has_side_effects: !READ_ONLY_TOOL_NAMES.has(t.name.toLowerCase()),
  }))

  return {
    host_type: 'dsh',
    host_session_id: options.sessionId ?? '',
    profile_id: options.model || 'rpa-text',
    workspace_root: effectiveWorkspace,
    system_prompt: '',
    tools,
    messages,
  }
}

function estimateTokensFromChars(chars: number): number {
  return Math.max(1, Math.ceil(Math.max(0, chars) / 4))
}

function estimateTokens(text: string): number {
  return estimateTokensFromChars(text.length)
}

/**
 * Translates a validated RPA/1 TurnRecord into DSH StreamChunk sequence.
 * Strictly obeys DSH adapter obligations:
 * - Tool arguments are ALWAYS raw JSON strings.
 * - `usage` is emitted BEFORE `finish`, and NOTHING is emitted after `finish`.
 */
export function rpaTurnToDshChunks(turn: RpaTurnPayload): { chunks: StreamChunk[]; isFinalStop: boolean } {
  const chunks: StreamChunk[] = []

  if (turn.status === 'CANCELLED') {
    chunks.push({
      type: 'finish',
      reason: {
        kind: 'aborted',
        failure: {
          message: turn.error_message || 'Cancelled by user in RPA',
          code: 'ABORTED',
        },
      },
    })
    return { chunks, isFinalStop: true }
  }

  if (turn.status === 'FAILED' || turn.status === 'DESYNCED') {
    chunks.push({
      type: 'finish',
      reason: {
        kind: 'error',
        failure: {
          message: turn.error_message || `RPA turn entered ${turn.status}`,
          code: turn.error_code || 'RPA_ERROR',
        },
      },
    })
    return { chunks, isFinalStop: true }
  }

  const parsed = turn.parsed_response ?? {}
  const envType = parsed.type ?? 'final'

  if (envType === 'error') {
    chunks.push({
      type: 'finish',
      reason: {
        kind: 'error',
        failure: {
          message: parsed.message || 'Web AI reported an unrecoverable error',
          code: parsed.error_code || 'WEB_AI_ERROR',
        },
      },
    })
    return { chunks, isFinalStop: true }
  }

  const inputTokens = estimateTokens(turn.prompt_text ?? '')
  let outputChars = 0
  let blockIndex = 0

  if (envType === 'tool_calls') {
    if (typeof parsed.message === 'string' && parsed.message.trim().length > 0) {
      const idx = blockIndex++
      chunks.push({ type: 'block-start', index: idx, blockType: 'text' })
      chunks.push({ type: 'text-delta', index: idx, text: parsed.message })
      chunks.push({ type: 'block-end', index: idx, block: { type: 'text', text: parsed.message } })
      outputChars += parsed.message.length
    }

    for (const call of parsed.calls ?? []) {
      const idx = blockIndex++
      const rawArgs =
        typeof call.raw_arguments === 'string'
          ? call.raw_arguments
          : JSON.stringify(call.arguments ?? {})
      chunks.push({ type: 'block-start', index: idx, blockType: 'tool-call' })
      chunks.push({
        type: 'tool-call-delta',
        index: idx,
        id: call.id,
        name: call.name,
        argumentsDelta: rawArgs,
      })
      chunks.push({
        type: 'block-end',
        index: idx,
        block: {
          type: 'tool-call',
          id: call.id,
          name: call.name,
          arguments: rawArgs,
        },
      })
      outputChars += call.name.length + rawArgs.length
    }

    const outputTokens = estimateTokensFromChars(outputChars)
    chunks.push({
      type: 'usage',
      usage: { inputTokens, outputTokens, totalTokens: inputTokens + outputTokens },
    })
    chunks.push({
      type: 'finish',
      reason: { kind: 'tool-calls' },
    })
    return { chunks, isFinalStop: false }
  }

  // `final` or `question`
  let text = typeof parsed.message === 'string' ? parsed.message : ''
  const verifiedArtifacts = turn.artifacts?.artifacts ?? []
  if (verifiedArtifacts.length > 0) {
    const lines = verifiedArtifacts.map(
      (a) => `- ${a.relative_path} (${a.mime}, ${a.size_bytes} bytes) -> ${a.isolated_path}`,
    )
    text += `\n\n[Local Artifacts]\n${lines.join('\n')}`
  }

  const idx = blockIndex++
  chunks.push({ type: 'block-start', index: idx, blockType: 'text' })
  chunks.push({ type: 'text-delta', index: idx, text })
  chunks.push({ type: 'block-end', index: idx, block: { type: 'text', text } })
  outputChars += text.length

  const outputTokens = estimateTokensFromChars(outputChars)
  chunks.push({
    type: 'usage',
    usage: { inputTokens, outputTokens, totalTokens: inputTokens + outputTokens },
  })
  chunks.push({
    type: 'finish',
    reason: { kind: 'stop' },
  })
  return { chunks, isFinalStop: true }
}
