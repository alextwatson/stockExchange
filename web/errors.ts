// errors.ts - what the trades that differ leave behind: an entry for each in errors.log, which the page's server writes.
//
// A page cannot write files, so it sends each entry to its own server: see functions/errors.ts. An entry waits here, and
// shows on the page, until the server says that it is in the file.

import type { Difference } from './feed'

export const FILE = 'errors.log'
const KEY = 'stockExchange.error.' // of an entry in the browser's storage

export interface Entry extends Difference {
  id: string // also in the file, so that one that is there twice can be told
  at: string // when it was found
}

/** An entry as it is in the file. */
export const textOf = (e: Entry) => ['==== ' + e.at + '  ' + e.id, e.history, ...e.test ? ['', e.test.trimEnd()] : [], '', ''].join('\n')

const TEXTS = ['id', 'at', 'text', 'why', 'history', 'test'] as const
export const isEntry = (e: unknown): e is Entry => typeof e === 'object' && e !== null && TEXTS.every(name => typeof (e as Entry)[name] === 'string') && (e as Entry).id !== ''

/** Gives an entry to the server, and ends once it is in the file. */
export async function send(entry: Entry) {
  const answer = await fetch('/errors', { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify(entry), signal: AbortSignal.timeout(20000) })
  if (answer.status === 204) return
  // Any other answer is not of functions/errors.ts, or it says why: a server without it may answer 200 with a page.
  const said = !answer.ok && answer.headers.get('content-type')?.startsWith('text/plain') ? await answer.text() : ''
  throw new Error(said.slice(0, 300) || 'the server answered ' + answer.status)
}

export class ErrorLog {
  readonly waiting: Entry[] = [] // the oldest first
  saved = 0 // since the page opened
  latest: Entry | null = null
  why = '' // the last one could not be saved
  private readonly unkept = new Set<string>() // those that the browser's storage has no room for
  private next = 0 // which one is sent next
  private busy = false
  private tries = 0
  private made = 0

  constructor(private readonly give: (entry: Entry) => Promise<void>, private readonly store: Storage | null, private readonly changed: () => void) {
    this.restore()
    void this.flush()
  }

  /** How many are only in the memory of the page, and lost if it closes now. */
  get loose(): number { return this.unkept.size }

  add(difference: Difference, now = new Date()) {
    const at = now.toISOString()
    const entry: Entry = { ...difference, at, id: at + '-' + String(++this.made).padStart(6, '0') + '-' + Math.random().toString(36).slice(2, 8) }
    this.waiting.push(entry)
    this.latest = entry
    this.keep(entry)
    this.changed()
    if (this.tries === 0) void this.flush() // else it is tried again soon
  }

  private keep(entry: Entry) {
    try {
      if (!this.store) throw new Error('no storage')
      this.store.setItem(KEY + entry.id, JSON.stringify(entry))
      this.unkept.delete(entry.id)
    } catch { this.unkept.add(entry.id) }
  }

  /** Those that a page before this one could not save. */
  private restore() {
    try {
      const keys = Array.from({ length: this.store?.length ?? 0 }, (_, i) => this.store!.key(i)).filter(key => key?.startsWith(KEY)) as string[]
      for (const key of keys.sort()) {
        let entry: unknown = null
        try { entry = JSON.parse(this.store!.getItem(key)!) } catch {}
        if (isEntry(entry)) this.waiting.push(entry)
      }
      this.latest = this.waiting.at(-1) ?? null
    } catch {} // no storage
  }

  private async flush() {
    if (this.busy) return
    this.busy = true
    try {
      while (this.waiting.length > 0) {
        this.next %= this.waiting.length
        const entry = this.waiting[this.next]
        await this.give(entry)
        this.waiting.splice(this.next, 1)
        this.saved++
        this.tries = 0
        this.why = ''
        this.unkept.delete(entry.id)
        try { this.store?.removeItem(KEY + entry.id) } catch {}
        // there is room again
        for (const other of this.waiting) if (this.unkept.has(other.id)) { this.keep(other); if (this.unkept.has(other.id)) break }
        this.changed()
      }
    } catch (problem) {
      this.why = (problem as Error).message
      this.next++ // the others do not wait for one that the server does not take
      setTimeout(() => void this.flush(), Math.min(30, 2 ** this.tries++) * 1000)
      this.changed()
    } finally {
      this.busy = false
    }
  }
}
