// errors.ts - the part of the server that writes errors.log: it answers POST /errors of the page.

import { appendFile } from 'node:fs/promises'
import { FILE, isEntry, textOf } from '../web/errors'

const saved = new Map<string, Promise<void>>() // by the ids, as the page sends an entry again when it got no answer

export async function onRequestPost({ request }: { request: Request }): Promise<Response> {
  // A page of another site can send only other types without asking first.
  if (!/^application\/json\b/i.test(request.headers.get('content-type') ?? '')) return new Response('an entry is JSON', { status: 415 })
  const entry: unknown = await request.json().catch(() => null)
  if (!isEntry(entry)) return new Response('this is not an entry of the error log', { status: 400 })
  if (!saved.has(entry.id)) saved.set(entry.id, appendFile(FILE, textOf(entry)))
  try {
    await saved.get(entry.id)
  } catch (problem) {
    saved.delete(entry.id)
    return new Response(FILE + ' could not be written: ' + (problem as Error).message, { status: 500 })
  }
  return new Response(null, { status: 204 })
}
