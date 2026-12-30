// market.ts - rebuilds the exchange from the lines that the engine prints. Prices are in cents.

export type Side = 'buy' | 'sell'

export type Result = { n: number } & (
  | { kind: 'order'; id: number; side: Side; qty: number; price: number; immediate: boolean }
  | { kind: 'trade'; qty: number; price: number; buy: number; sell: number }
  | { kind: 'cancel'; id: number; qty: number }
  | { kind: 'auction'; qty: number; price: number } // qty is 0 if nothing matched
  | { kind: 'open' }
  | { kind: 'close' }
  | { kind: 'reject'; line: number; why: string }
)

export interface Order { id: number; side: Side; qty: number; price: number }
export interface Level { price: number; qty: number; orders: number }
export interface Trade { n: number; qty: number; price: number; buy: number; sell: number }

const PRICE = '(\\d+)\\.(\\d\\d)'
const LINE = /^#(\d+) +(.*?)\s*$/
const ORDER = new RegExp('^order (\\d+): (buy|sell) (\\d+) at ' + PRICE + '( immediate)?$')
const TRADE = new RegExp('^trade: (\\d+) at ' + PRICE + ' \\(buy order (\\d+), sell order (\\d+)\\)$')
const AUCTION = new RegExp('^auction: (\\d+) shares at ' + PRICE + '$')
const CANCEL = /^cancelled order (\d+): (\d+) shares$/
const REJECT = /^line (\d+) rejected: (.*)$/

const cents = (dollars: string, rest: string) => Number(dollars) * 100 + Number(rest)

/** Reads one line of results, or gives null for any other line. */
export function readLine(text: string): Result | null {
  const line = LINE.exec(text)
  if (!line) return null
  const n = Number(line[1])
  const said = line[2]
  let m: RegExpExecArray | null
  if ((m = ORDER.exec(said))) return { n, kind: 'order', id: Number(m[1]), side: m[2] as Side, qty: Number(m[3]), price: cents(m[4], m[5]), immediate: Boolean(m[6]) }
  if ((m = TRADE.exec(said))) return { n, kind: 'trade', qty: Number(m[1]), price: cents(m[2], m[3]), buy: Number(m[4]), sell: Number(m[5]) }
  if ((m = CANCEL.exec(said))) return { n, kind: 'cancel', id: Number(m[1]), qty: Number(m[2]) }
  if ((m = AUCTION.exec(said))) return { n, kind: 'auction', qty: Number(m[1]), price: cents(m[2], m[3]) }
  if (said === 'auction: nothing matched') return { n, kind: 'auction', qty: 0, price: 0 }
  if (said === 'market open') return { n, kind: 'open' }
  if (said === 'market closed') return { n, kind: 'close' }
  if ((m = REJECT.exec(said))) return { n, kind: 'reject', line: Number(m[1]), why: m[2] }
  return null
}

export const dollars = (price: number) => Math.floor(price / 100) + '.' + String(price % 100).padStart(2, '0')

const MOST_TRADES = 2000 // that are kept to show; the totals count all

export class Market {
  readonly orders = new Map<number, Order>()
  trades: Trade[] = []
  isOpen = false
  seen = 0 // the number of the last result
  tradeCount = 0
  volume = 0
  first = 0 // price of the first trade, 0 if none
  last = 0

  /** After a crash the engine can repeat results, with the same numbers: those count once. */
  apply(result: Result): boolean {
    if (result.n <= this.seen) return false
    this.seen = result.n
    switch (result.kind) {
      case 'order':
        this.orders.set(result.id, { id: result.id, side: result.side, qty: result.qty, price: result.price })
        break
      case 'trade':
        this.fill(result.buy, result.qty)
        this.fill(result.sell, result.qty)
        this.trades.push({ n: result.n, qty: result.qty, price: result.price, buy: result.buy, sell: result.sell })
        if (this.trades.length > MOST_TRADES * 2) this.trades = this.trades.slice(-MOST_TRADES)
        this.tradeCount++
        this.volume += result.qty
        this.first ||= result.price
        this.last = result.price
        break
      case 'cancel':
        this.orders.delete(result.id)
        break
      case 'open':
        this.isOpen = true
        break
      case 'close':
        this.isOpen = false
        break
    }
    return true
  }

  private fill(id: number, qty: number) {
    const order = this.orders.get(id)
    if (!order) return
    order.qty -= qty
    if (order.qty <= 0) this.orders.delete(id)
  }

  /** The waiting orders of a side, first to trade first. */
  waiting(side: Side): Order[] {
    const way = side === 'buy' ? -1 : 1
    return Array.from(this.orders.values()).filter(o => o.side === side)
      .sort((a, b) => (a.price - b.price) * way || a.id - b.id)
  }

  /** The best prices of a side, with all the shares that wait there. */
  levels(side: Side, most: number): Level[] {
    const at = new Map<number, Level>()
    for (const order of this.orders.values()) {
      if (order.side !== side) continue
      const level = at.get(order.price)
      if (level) { level.qty += order.qty; level.orders++ }
      else at.set(order.price, { price: order.price, qty: order.qty, orders: 1 })
    }
    const way = side === 'buy' ? -1 : 1
    return Array.from(at.values()).sort((a, b) => (a.price - b.price) * way).slice(0, most)
  }
}
