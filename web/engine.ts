// engine.ts - the C++ engine of the exchange, running in this page: see engine.cpp.

import program from './engine.cpp?wasm'
import type { Side } from './market'

interface Exports {
  memory: WebAssembly.Memory
  _initialize?: () => void
  room: (size: number) => number
  start: () => void
  run: (size: number) => number
  best: (side: number) => number
  fills: (side: number, price: number, qty: number) => number
}

export class Engine {
  private printed = ''
  private readonly text = new TextDecoder()

  private constructor(private readonly c: Exports) {}

  static async load(): Promise<Engine> {
    let engine: Engine | null = null
    // What the engine asks of its system: only to print. The rest of src/main.cpp, such as its files, is not used here.
    const system: Record<string, (...args: number[]) => number> = {
      fd_write: (_fd, list, count, written) => engine!.print(list, count, written),
    }
    const imports = { wasi_snapshot_preview1: new Proxy(system, { get: (has, name: string) => has[name] ?? (() => 52) }) }
    const { instance } = await WebAssembly.instantiate(program as BufferSource, imports) as WebAssembly.WebAssemblyInstantiatedSource
    engine = new Engine(instance.exports as unknown as Exports)
    engine.c._initialize?.()
    engine.restart()
    return engine
  }

  private print(list: number, count: number, written: number): number {
    const memory = new DataView(this.c.memory.buffer)
    let sum = 0
    for (let i = 0; i < count; i++) {
      const from = memory.getUint32(list + i * 8, true)
      const size = memory.getUint32(list + i * 8 + 4, true)
      this.printed += this.text.decode(new Uint8Array(this.c.memory.buffer, from, size), { stream: true })
      sum += size
    }
    memory.setUint32(written, sum, true)
    return 0
  }

  /** The engine gives -1 for what it does not take, such as a price that is no number: a mistake of the page. */
  private right(answer: number): number {
    if (answer < 0) throw new Error('the engine was used wrongly')
    return answer
  }

  /** Begins again with an empty book. */
  restart() {
    this.c.start()
    this.printed = ''
  }

  /** The best price that waits on a side, in cents, or 0. */
  best(side: Side): number {
    return this.right(this.c.best(side === 'buy' ? 0 : 1))
  }

  /** Whether an order would trade in full at once. */
  fills(side: Side, price: number, qty: number): boolean {
    return this.right(this.c.fills(side === 'buy' ? 0 : 1, price, qty)) !== 0
  }

  /** Runs commands, one on each line, and gives what the engine prints. */
  run(commands: string): string {
    const bytes = new TextEncoder().encode(commands)
    const room = this.c.room(bytes.length)
    if (room === 0) throw new Error('the engine is out of memory')
    new Uint8Array(this.c.memory.buffer, room, bytes.length).set(bytes)
    const ok = this.right(this.c.run(bytes.length))
    const printed = this.printed
    this.printed = ''
    if (!ok) throw new Error('the engine is out of memory')
    return printed
  }
}
