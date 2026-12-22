// Minimal structural TypeScript declarations matching @deepseek-ai/dsh-llm & DSH Desktop WebServer.

export interface LlmFailure {
  readonly message: string
  readonly code: string
  readonly status?: number
}

export interface TextBlock {
  type: 'text'
  text: string
}

export interface ReasoningBlock {
  type: 'reasoning'
  text: string
}

export interface ToolCallBlock {
  type: 'tool-call'
  id: string
  name: string
  arguments: string
}

export interface ImageBlock {
  type: 'image'
  attachment?: { id?: string; mimeType?: string; width?: number; height?: number; bytes?: number }
  offloaded?: true
}

export interface FileBlock {
  type: 'file'
  attachment?: { id?: string; name?: string; mimeType?: string; bytes?: number }
}

export type ContentBlock = TextBlock | ReasoningBlock | ToolCallBlock | ImageBlock | FileBlock | Record<string, unknown>

export interface RequestMessage {
  readonly role: 'system' | 'developer' | 'user' | 'assistant' | 'tool' | string
  readonly content: readonly ContentBlock[] | string
  readonly source?: Record<string, unknown>
  readonly isError?: boolean
}

export interface ToolSchema {
  name: string
  description: string
  parameters: Record<string, unknown>
}

export interface GenerateOptions {
  provider: string
  model: string
  messages: RequestMessage[]
  system?: string
  tools?: ToolSchema[]
  temperature?: number
  maxTokens?: number
  stop?: string[]
  signal?: AbortSignal
  sessionId?: string
  purpose?: string
}

export interface TokenUsage {
  inputTokens: number
  outputTokens: number
  totalTokens?: number
}

export type FinishReason =
  | { kind: 'stop' }
  | { kind: 'tool-calls' }
  | { kind: 'max-tokens' }
  | { kind: 'aborted'; failure: LlmFailure }
  | { kind: 'error'; failure: LlmFailure }

export type StreamChunk =
  | { type: 'block-start'; index: number; blockType: string }
  | { type: 'text-delta'; index: number; text: string }
  | { type: 'reasoning-delta'; index: number; text: string }
  | { type: 'tool-call-delta'; index: number; id: string; name?: string; argumentsDelta: string }
  | { type: 'block-end'; index: number; block: ContentBlock }
  | { type: 'usage'; usage: TokenUsage }
  | { type: 'finish'; reason: FinishReason }

export interface LlmProviderInfo {
  id: string
  name: string
}

export interface LlmModelContext {
  contextWindow: number
  maxOutputTokens?: number
}

export interface LlmModelInfo {
  provider: string
  id: string
  name: string
  description?: string
  context?: LlmModelContext
  inputModalities?: readonly ('text' | 'image')[]
}

export interface LlmResolvedModelInfo extends LlmModelInfo {
  context?: LlmModelContext
}

export interface ResolvedRetryPolicy {
  readonly mode: 'normal'
  readonly maxRetries: number
  readonly retryableCodes: readonly string[]
  readonly initialDelayMs: number
  readonly maxDelayMs: number
  readonly jitterRatio: number
}

export interface PreparedAdapterCall {
  readonly model: LlmResolvedModelInfo
  stream(options: GenerateOptions): AsyncIterable<StreamChunk>
}

export interface DshHttpRequest {
  method?: string
  url?: string
  headers?: Record<string, string | string[] | undefined>
  on?(event: string, listener: (...args: unknown[]) => void): void
  destroy?(): void
}

export interface DshHttpResponse {
  statusCode: number
  setHeader?(name: string, value: string): void
  writeHead?(statusCode: number, headers?: Record<string, string>): void
  end(body?: string | Uint8Array): void
}

export interface DshWebServerRoute {
  kind: 'exact' | 'prefix'
  path: string
  handler: (req: DshHttpRequest, res: DshHttpResponse) => void | Promise<void>
}

export interface DshWebServer {
  register(route: DshWebServerRoute): () => void
  tapIndex?: (fn: (html: string) => string) => () => void
}

export interface DshConnectionFence {
  requestRejection?: (req: DshHttpRequest) => number | boolean | null | undefined
}

export interface DshIndexInjectRow {
  kind: string
  placement?: string
  src?: string
  text?: string
}

export interface DshLlmService {
  registerAdapter(providers: string[], adapter: unknown): () => void
  listProviders?(): LlmProviderInfo[]
  listModels?(provider: string): Promise<readonly LlmModelInfo[]>
  stream?(options: GenerateOptions): AsyncIterable<StreamChunk>
}

export interface DshPluginContext {
  llm?: DshLlmService
  webServer?: DshWebServer
  connection?: DshConnectionFence
  logger?: {
    info?: (...args: unknown[]) => void
    warn?: (...args: unknown[]) => void
    error?: (...args: unknown[]) => void
  }
  on?: (event: string, listener: (...args: unknown[]) => void) => () => void
  inject?: (deps: string[], callback: (ctx: DshPluginContext) => void) => () => void
  effect?: (fn: () => (() => void) | void, label?: string) => () => void
  get?: (key: string) => unknown
}
