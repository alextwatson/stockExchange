import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { onRequestPost } from '../functions/errors'
import { ErrorLog, isEntry, send, textOf, type Entry } from './errors'

const disk = vi.hoisted(() => ({ files: new Map<string, string>(), broken: '', slow: null as Promise<void> | null }))
vi.mock('node:fs/promises', () => ({
  appendFile: async (file: string, text: string) => {
    await disk.slow
    if (disk.broken) throw new Error(disk.broken)
    disk.files.set(file, (disk.files.get(file) ?? '') + text)
  },
}))

const difference = (n: number) => ({ text: 'Only in the engine: ' + n, why: 'why ' + n, history: 'Only in the engine: ' + n + '\nwhy ' + n + '\n  a note', test: 'it("' + n + '")\n' })
const entry = (n: number): Entry => ({ ...difference(n), id: 'id-' + n, at: '2026-12-31T20:00:00.000Z' })
const post = (body: unknown, type = 'application/json') => onRequestPost({ request: new Request('https://page.test/errors', { method: 'POST', headers: { 'content-type': type }, body: JSON.stringify(body) }) })
const written = () => disk.files.get('errors.log') ?? ''
const countOf = (text: string) => written().split(text).length - 1

/** What a browser has, with room for so many characters. */
function room(most = Infinity, kept = new Map<string, string>()) {
  return {
    kept,
    get length() { return kept.size },
    key: (i: number) => Array.from(kept.keys())[i] ?? null,
    getItem: (key: string) => kept.get(key) ?? null,
    setItem(key: string, value: string) {
      const size = Array.from(kept).reduce((sum, [k, v]) => sum + (k === key ? 0 : v.length), value.length)
      if (size > most) throw new Error('QuotaExceededError')
      kept.set(key, value)
    },
    removeItem: (key: string) => { kept.delete(key) },
    clear: () => kept.clear(),
  }
}

beforeEach(() => { vi.useFakeTimers(); disk.files.clear(); disk.broken = ''; disk.slow = null })
afterEach(() => { vi.useRealTimers(); vi.unstubAllGlobals() })
const settle = (ms = 0) => vi.advanceTimersByTimeAsync(ms)

describe('the server', () => {
  it('adds an entry to the end of the file, whole', async () => {
    disk.files.set('errors.log', 'before\n')
    expect((await post(entry(1))).status).toBe(204)
    expect(written()).toBe('before\n==== 2026-12-31T20:00:00.000Z  id-1\nOnly in the engine: 1\nwhy 1\n  a note\n\nit("1")\n\n')
  })

  it('writes an entry once that comes twice, also at the same time', async () => {
    let done = () => {}
    disk.slow = new Promise(resolve => { done = resolve })
    const both = [post(entry(2)), post(entry(2))]
    done()
    expect((await Promise.all(both)).map(a => a.status)).toEqual([204, 204])
    expect((await post(entry(2))).status).toBe(204)
    expect(countOf('id-2')).toBe(1)
  })

  it('says why it could not write, and writes it the next time', async () => {
    disk.broken = 'the disk is full'
    const answer = await post(entry(3))
    expect([answer.status, await answer.text()]).toEqual([500, 'errors.log could not be written: the disk is full'])
    disk.broken = ''
    expect((await post(entry(3))).status).toBe(204)
    expect(countOf('id-3')).toBe(1)
  })

  it('takes nothing else', async () => {
    expect((await post(entry(4), 'text/plain')).status).toBe(415)
    for (const body of [null, 5, {}, { ...entry(4), id: '' }, { ...entry(4), history: 1 }]) expect((await post(body)).status).toBe(400)
    expect(written()).toBe('')
    expect(isEntry(entry(4))).toBe(true)
  })
})

describe('sending', () => {
  const answers = (answer: Response) => vi.stubGlobal('fetch', async () => answer)
  it('takes only the answer that the entry is in the file', async () => {
    answers(new Response(null, { status: 204 }))
    await expect(send(entry(1))).resolves.toBeUndefined()
    answers(new Response('<p>a page</p>', { status: 200, headers: { 'content-type': 'text/html' } }))
    await expect(send(entry(1))).rejects.toThrow('the server answered 200')
    answers(new Response('<p>not found</p>', { status: 404, headers: { 'content-type': 'text/html' } }))
    await expect(send(entry(1))).rejects.toThrow('the server answered 404')
    answers(new Response('errors.log could not be written: full', { status: 500 }))
    await expect(send(entry(1))).rejects.toThrow('errors.log could not be written: full')
  })
})

describe('the error log', () => {
  // without a real request, which does not go by the clock of the tests
  const toServer = async (e: Entry) => {
    if (disk.broken) throw new Error('errors.log could not be written: ' + disk.broken)
    disk.files.set('errors.log', written() + textOf(e))
  }

  it('saves all of a bad night, in order, and keeps none back', async () => {
    const log = new ErrorLog(toServer, room(), () => {})
    for (let n = 0; n < 7800; n++) log.add({ ...difference(n), history: 'night ' + n + '.' })
    await settle()
    expect([log.saved, log.waiting.length, log.loose]).toEqual([7800, 0, 0])
    expect(Array.from(written().matchAll(/^night (\d+)\.$/gm), m => Number(m[1]))).toEqual(Array.from({ length: 7800 }, (_, n) => n))
  })

  it('keeps an entry until it is in the file, says why, and tries again', async () => {
    disk.broken = 'the disk is full'
    const drawn: string[] = []
    const log: ErrorLog = new ErrorLog(toServer, room(), () => drawn.push(log.waiting.length + ' ' + log.why))
    for (let n = 0; n < 30; n++) log.add(difference(n))
    await settle(60000)
    expect([log.saved, log.waiting.length, log.why]).toEqual([0, 30, 'errors.log could not be written: the disk is full'])
    expect(drawn).toContain('30 ' + log.why)
    disk.broken = ''
    await settle(31000)
    expect([log.saved, log.waiting.length, log.why]).toEqual([30, 0, ''])
    for (let n = 0; n < 30; n++) expect(countOf('it("' + n + '")')).toBe(1)
  })

  it('does not let one that the server never takes stop the others', async () => {
    const log = new ErrorLog(async e => { if (e.text.endsWith(': 1')) throw new Error('too large'); await toServer(e) }, room(), () => {})
    for (let n = 0; n < 4; n++) log.add(difference(n))
    await settle(5000)
    expect(log.waiting.map(e => e.text)).toEqual(['Only in the engine: 1'])
    log.add(difference(4))
    await settle(120000)
    expect([log.saved, log.waiting.length]).toEqual([4, 1])
  })

  it('has those that were not saved again when the page is built again', async () => {
    const store = room()
    const before = new ErrorLog(() => new Promise(() => {}), store, () => {})
    for (let n = 0; n < 25; n++) before.add(difference(n), new Date(1e12 + n))
    store.kept.set('stockExchange.error.x', 'broken')
    store.kept.set('another', 'thing')
    const after = new ErrorLog(toServer, store, () => {})
    expect(after.waiting.map(e => e.text)).toEqual(before.waiting.map(e => e.text))
    expect(after.latest!.text).toBe('Only in the engine: 24')
    await settle()
    expect(after.saved).toBe(25)
    expect(Array.from(store.kept.keys())).toEqual(['stockExchange.error.x', 'another'])
  })

  it('says how many are only in memory, and stores those once there is room', async () => {
    let open = false
    const one = JSON.stringify(entry(1)).length + 60
    const log = new ErrorLog(async () => { if (!open) throw new Error('no') }, room(one * 2), () => {})
    for (let n = 0; n < 5; n++) log.add(difference(n))
    await settle()
    expect([log.waiting.length, log.loose]).toEqual([5, 3])
    open = true
    await settle(60000)
    expect([log.saved, log.loose]).toEqual([5, 0])
  })

  it('works without any storage', async () => {
    const log = new ErrorLog(toServer, null, () => {})
    log.add(difference(1))
    expect(log.loose).toBe(1)
    await settle()
    expect([log.saved, log.loose]).toEqual([1, 0])
  })

  it('writes an entry without a test too', () => {
    expect(textOf({ ...entry(1), test: '' })).toBe('==== 2026-12-31T20:00:00.000Z  id-1\nOnly in the engine: 1\nwhy 1\n  a note\n\n')
  })
})
