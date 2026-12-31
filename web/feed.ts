// feed.ts - the live orders and trades of Bitstamp, a real exchange, and a check of the C++ engine with them.
//
// The engine gets every order of the exchange and matches it itself. Its trades must be those of the exchange.
// Amounts are in units of 0.00000001 bitcoin, and prices in cents.

import { dollars, readLine, type Result, type Side } from './market'

export const UNITS = 1e8
const MOST = 1e9 // the most that the engine takes in one order, 10 bitcoin, and its highest price in cents

// The kinds of orders, by order_subtype, from 88,000 recorded messages, as the documentation was not to be had. Those of
// 2 (market), 4, 6 and 20 were gone in the moment that they came. 4 often traded in part, so it is immediate or cancel.
// All 30 of 6 and 20 traded in full: they may be fill or kill, and are taken as that.
const POST_ONLY = 5
const BY_VALUE = 1 // a market order. One to buy is for a sum of dollars: its amount is 0, until it trades. One to sell has its amount.
const NEVER_WAIT = new Set([BY_VALUE, 2, 4, 6, 20])
const ALL_OR_NOTHING = new Set([6, 20])
const LATE = 3e6 // microseconds after which a trade that only one side made counts as a difference

export interface Matcher {
  run(commands: string): string
  /** The best price that waits on a side, or 0. */
  best(side: Side): number
  /** Whether an order would trade in full at once. */
  fills(side: Side, price: number, qty: number): boolean
}

export interface OrderEvent { id_str: string; order_type: number; order_subtype: number; price_str: string; amount_str: string; amount_traded: string; microtimestamp: string }
export interface TradeEvent { buy_order_id: number; sell_order_id: number; price_str: string; amount_str: string; microtimestamp: string }
export interface Snapshot { microtimestamp: string; bids: string[][]; asks: string[][] } // each: price, amount, id
export type Message = [event: string, data: OrderEvent | TradeEvent]
/** What is needed to make a few orders happen again: those that waited, and what Bitstamp said after that. */
export interface Case { book: Snapshot; messages: Message[] }

export interface Score {
  agree: number
  differ: number
  moved: number // of those that agree, how many came in another order
  open: number // trades that nobody compared, as the connection ended too soon after them
  orders: number
  differences: Difference[] // the latest first, all of them: the page takes them out as they go to the error log
}

/** A trade that only one side made, with all that the page heard of its two orders. */
export interface Difference {
  text: string
  why: string // what the messages say about it
  history: string // all of it, to read or to copy
  test: string // for feed.test.ts, or '' without a second engine
}

type By = 'Bitstamp' | 'engine'
type What = 'came' | 'changed' | 'went away' | 'trade' | 'cancelled' | 'not given'
interface Raw { n: number; message: Message } // n counts up, as they came
// qty is what traded, other with whom, and more how much more the engine has of the order after it
interface Note { at: number; by: By; what: What; text: string; qty: number; other: string; more: number; raw?: Raw }

interface Story {
  notes: Note[]
  out: number // how many notes were left out
  outAt: number // when the latest of those was
  has: number // how much the engine has of the order now, on which side and at which price
  side: Side
  price: number
}

const WHATS = new Map<string, What>([['order_created', 'came'], ['order_changed', 'changed'], ['order_deleted', 'went away']])
const KEEP = 1e7 // microseconds that the notes of an order stay after the last one: longer than LATE
const MOST_NOTES = 40 // of one order, but for those of the last KEEP

/** The oldest note that may be left out: not the first that says how the order came to a side, or that it did not. */
const oldest = (notes: Note[]) => notes.findIndex((n, i) => (n.what !== 'came' && n.what !== 'not given') || notes.findIndex(m => m.by === n.by && m.what === n.what) < i)
export const newScore = (): Score => ({ agree: 0, differ: 0, moved: 0, open: 0, orders: 0, differences: [] })

// line is what waited in the engine at its price then
interface Trade { key: string; at: number; buy: string; sell: string; price: number; qty: number; line: string[] }

const amount = (qty: number) => (qty / UNITS).toFixed(8)
const units = (amount: string) => Math.round(Number(amount) * UNITS)
const cents = (price: string) => Math.round(Number(price) * 100)

export class Mirror {
  private readonly owner = new Map<number, string>() // of an order that waits in the engine: its id at the exchange
  private readonly left = new Map<number, number>() // what is left of it
  private readonly parts = new Map<string, number[]>() // and back: an order can be more than one in the engine
  private readonly theirs: Trade[] = []
  private readonly ours: Trade[] = []
  private readonly notes = new Map<string, Story>() // of an order at the exchange: what happened to it
  private readonly sums = new Set<string>() // the orders for a sum of dollars, until they go away
  private swept = 0
  private came = 0
  private from = Infinity

  /** spare gives a second engine, with an empty book, to replay a difference in. */
  constructor(private readonly engine: Matcher, readonly score: Score, private readonly printed: (text: string) => void, private readonly spare?: () => Matcher) {}

  /** Begins with the whole book. The engine must be empty. */
  begin(book: Snapshot) {
    this.from = Number(book.microtimestamp)
    const rows = book.bids.map(row => ({ side: 'buy' as Side, row })).concat(book.asks.map(row => ({ side: 'sell' as Side, row })))
    // the ids count up, so the first in line comes first
    rows.sort((a, b) => a.row[2].length - b.row[2].length || (a.row[2] < b.row[2] ? -1 : 1))
    const all = { text: 'OPEN\n', owners: [] as string[] }
    for (const { side, row } of rows) {
      this.note(row[2], { at: this.from, by: 'Bitstamp', what: 'came', text: 'with the book: ' + side + ' ' + row[1] + ' at ' + row[0] })
      if (cents(row[0]) >= 1 && cents(row[0]) <= MOST) this.order(all, row[2], side, cents(row[0]), units(row[1]), false)
    }
    this.run(all, this.from)
    this.swept = this.from
  }

  take(event: string, data: OrderEvent | TradeEvent) {
    const at = Number(data.microtimestamp)
    if (at <= this.from) return // the book has it already
    const raw: Raw = { n: this.came++, message: [event, data] }
    if (event === 'trade') {
      const t = data as TradeEvent
      this.add('Bitstamp', String(t.buy_order_id), String(t.sell_order_id), cents(t.price_str), units(t.amount_str), at, raw)
    } else {
      const o = data as OrderEvent
      const what = WHATS.get(event)
      if (!what) return
      this.heard(what, o, at, raw)
      if (event === 'order_created') this.created(o, at)
      else if (this.sums.has(o.id_str)) this.traded(o, at)
      else if (event === 'order_deleted') this.deleted(o.id_str, at)
      if (event === 'order_deleted') this.sums.delete(o.id_str)
    }
    this.compare(at)
    this.sweep(at)
  }

  /** How many orders it has notes of. */
  get noted(): number { return this.notes.size }
  notesOf(id: string): number { return this.notes.get(id)?.notes.length ?? 0 }

  private note(id: string, note: Omit<Note, 'qty' | 'other' | 'more'> & Partial<Note>): Story {
    const story: Story = this.notes.get(id) ?? { notes: [], out: 0, outAt: 0, has: 0, side: 'buy', price: 0 }
    if (story.notes.length === 0) this.notes.set(id, story)
    story.notes.push({ qty: 0, other: '', more: 0, ...note })
    story.has += note.more ?? 0
    // What the page says of a mismatch rests on the notes from about its time, so those all stay.
    while (story.notes.length > MOST_NOTES) {
      const i = oldest(story.notes)
      if (i < 0 || story.notes[i].at >= note.at - KEEP) break
      story.outAt = Math.max(story.outAt, story.notes[i].at)
      story.notes.splice(i, 1)
      story.out++
    }
    return story
  }

  private heard(what: What, o: OrderEvent, at: number, raw: Raw) {
    const text = what === 'came'
      ? (o.order_type === 0 ? 'buy ' : 'sell ') + o.amount_str + ' at ' + o.price_str + ', kind ' + o.order_subtype
      : o.amount_str + ' left at ' + o.price_str + ', ' + o.amount_traded + ' traded'
    this.note(o.id_str, { at, by: 'Bitstamp', what, text, qty: units(o.amount_traded), raw })
  }

  /** Forgets the orders that neither wait nor were heard of lately, so that the notes do not grow without end. */
  private sweep(now: number) {
    if (now - this.swept < KEEP) return
    this.swept = now
    for (const [id, { notes }] of this.notes) {
      if (!this.parts.has(id) && notes[notes.length - 1].at < now - KEEP) this.notes.delete(id)
    }
  }

  private created(o: OrderEvent, at: number) {
    if (this.parts.has(o.id_str)) return
    const side: Side = o.order_type === 0 ? 'buy' : 'sell'
    const now = NEVER_WAIT.has(o.order_subtype)
    let price = cents(o.price_str)
    // a market order has no real price
    if (now) price = Math.min(MOST, Math.max(1, price))
    const skip = (why: string) => this.note(o.id_str, { at, by: 'engine', what: 'not given', text: why })
    if (price < 1 || price > MOST) return skip('its price is one that the engine does not take')
    this.score.orders++
    if (o.order_subtype === BY_VALUE && units(o.amount_str) === 0) {
      this.sums.add(o.id_str) // the engine gets its trades, one by one: see traded()
      return
    }
    if (o.order_subtype === POST_ONLY) {
      const other = this.engine.best(side === 'buy' ? 'sell' : 'buy')
      if (other > 0 && (side === 'buy' ? other <= price : other >= price)) return skip('it is post-only, and would trade at once')
    }
    if (ALL_OR_NOTHING.has(o.order_subtype) && !this.engine.fills(side, price, units(o.amount_str))) return skip('it would not trade in full')
    const all = { text: '', owners: [] as string[] }
    // Not amount_at_create: an order that moved to another price has a new id, but there still its very first amount.
    this.order(all, o.id_str, side, price, units(o.amount_str), now)
    this.run(all, at)
  }

  /** A trade of an order for a sum of dollars. Only its amount is taken from the exchange: with whom, and at which price, is for the engine to find. */
  private traded(o: OrderEvent, at: number) {
    const side: Side = o.order_type === 0 ? 'buy' : 'sell'
    const all = { text: '', owners: [] as string[] }
    this.order(all, o.id_str, side, side === 'buy' ? MOST : 1, units(o.amount_traded), true)
    this.run(all, at)
  }

  private deleted(id: string, at: number) {
    const parts = this.parts.get(id)
    if (parts) this.run({ text: parts.map(part => 'CANCEL ' + part + '\n').join(''), owners: [] }, at)
  }

  /** Adds the commands for an order: more than one if it is too large for the engine. */
  private order(to: { text: string; owners: string[] }, id: string, side: Side, price: number, qty: number, now: boolean) {
    for (; qty > 0; qty -= MOST) {
      to.text += (side === 'buy' ? 'BUY ' : 'SELL ') + Math.min(qty, MOST) + ' ' + dollars(price) + (now ? ' IMMEDIATE' : '') + '\n'
      to.owners.push(id)
    }
  }

  private run({ text, owners }: { text: string; owners: string[] }, at: number) {
    if (text === '') return
    const out = this.engine.run(text)
    this.printed(out)
    let next = 0
    for (const line of out.split('\n')) {
      const result = readLine(line)
      if (result) next += this.result(result, owners[next], at)
    }
  }

  private result(r: Result, owner: string, at: number): number {
    if (r.kind === 'order') {
      this.owner.set(r.id, owner)
      this.left.set(r.id, r.qty)
      this.parts.set(owner, (this.parts.get(owner) ?? []).concat(r.id))
      const story = this.note(owner, { at, by: 'engine', what: 'came', more: r.qty, text: 'as order ' + r.id + ': ' + r.side + ' ' + amount(r.qty) + ' at ' + dollars(r.price) + (r.immediate ? ', now or never' : '') })
      story.side = r.side
      story.price = r.price
      return 1
    }
    if (r.kind === 'trade') {
      this.add('engine', this.owner.get(r.buy)!, this.owner.get(r.sell)!, r.price, r.qty, at)
      for (const id of [r.buy, r.sell]) {
        const left = this.left.get(id)! - r.qty
        if (left > 0) this.left.set(id, left)
        else this.forget(id)
      }
    }
    if (r.kind === 'cancel') {
      const owner = this.owner.get(r.id)
      if (owner !== undefined) this.note(owner, { at, by: 'engine', what: 'cancelled', more: -r.qty, text: 'order ' + r.id + ', ' + amount(r.qty) + ' left' })
      this.forget(r.id)
    }
    return 0
  }

  private forget(id: number) {
    const owner = this.owner.get(id)
    if (owner === undefined) return
    const rest = this.parts.get(owner)!.filter(part => part !== id)
    if (rest.length > 0) this.parts.set(owner, rest)
    else this.parts.delete(owner)
    this.owner.delete(id)
    this.left.delete(id)
  }

  /** Adds a trade, to the one before it if that is of the same two orders in the same moment: see order(). */
  private add(by: By, buy: string, sell: string, price: number, qty: number, at: number, raw?: Raw) {
    const text = amount(qty) + ' at ' + dollars(price) + ' with '
    const more = by === 'engine' ? -qty : 0
    this.note(buy, { at, by, what: 'trade', text: text + sell, qty, other: sell, more, raw })
    this.note(sell, { at, by, what: 'trade', text: text + buy, qty, other: buy, more, raw })
    const to = by === 'engine' ? this.ours : this.theirs
    const last = to[to.length - 1]
    if (last && last.at === at && last.buy === buy && last.sell === sell && last.price === price) last.qty += qty
    else to.push({ key: '', at, buy, sell, price, qty, line: this.spare ? this.lineAt(price) : [] })
  }

  /** The orders that wait in the engine at a price, the first in line first. The ids of the engine count up. */
  private lineAt(price: number): string[] {
    const line: string[] = []
    for (const [id, qty] of this.left) {
      const owner = this.owner.get(id)!
      const story = this.notes.get(owner)
      if (story?.price === price) line.push('  ' + story.side.padEnd(4) + '  ' + amount(qty) + '  order ' + owner)
    }
    return line
  }

  /** Ends it. Trades that only one side made so far count as not compared: the other side may have been about to. */
  end() {
    this.match(Infinity)
    this.score.open += this.theirs.length + this.ours.length
    this.theirs.length = this.ours.length = 0
  }

  /** Compares all that is there, as if nothing more came. */
  settle() {
    this.compare(Infinity)
  }

  private compare(now: number) {
    this.match(now)
    this.late(this.theirs, now, 'Bitstamp')
    this.late(this.ours, now, 'engine')
  }

  /** Crosses off the trades that both made. Those of this very moment may still grow. */
  private match(now: number) {
    const key = (t: Trade) => t.key ||= [t.buy, t.sell, t.price, t.qty].join(' ')
    for (let i = 0; i < this.theirs.length;) {
      const theirs = this.theirs[i]
      if (theirs.at >= now) break
      const at = this.ours.findIndex(ours => ours.at < now && key(ours) === key(theirs))
      if (at < 0) { i++; continue }
      if (at !== 0 || i !== 0) this.score.moved++
      this.score.agree++
      this.ours.splice(at, 1)
      this.theirs.splice(i, 1)
    }
  }

  private late(trades: Trade[], now: number, by: By) {
    while (trades.length > 0 && trades[0].at < now - LATE) {
      const t = trades.shift()!
      this.score.differ++
      const text = (by === 'engine' ? 'Only in the engine: ' : 'Only at Bitstamp: ') + amount(t.qty) + ' at ' + dollars(t.price) + ', buy order ' + t.buy + ', sell order ' + t.sell
      const why = by === 'engine' ? this.whyNotThere(t) : this.whyNotHere(t)
      const found = this.spare && this.replayed(t, text, this.spare)
      const history = [text, why, ...found ? [found.again] : [], ...this.story('Buy', t.buy), ...this.story('Sell', t.sell),
        ...found ? ['In the engine at ' + dollars(t.price) + ' just before ' + (by === 'engine' ? 'the trade' : 'the page heard of the trade') + ', the first in line first', ...t.line.length > 0 ? t.line : ['  nothing']] : [], 'Times are in UTC.'].join('\n')
      this.score.differences.unshift({ text, why, history, test: found?.test ?? '' })
    }
  }

  /** Makes only the orders of a trade happen again, to see whether it differs again. */
  private replayed(t: Trade, text: string, spare: () => Matcher) {
    const { small, whole } = this.caseOf(t)
    let again: string
    try {
      const found = replay(small, spare()).differences.some(d => d.text === text)
      again = !whole ? 'It could not be replayed as it was, as some notes of these orders were left out.' : found
        ? 'It happens again with only the messages of these orders and those that they traded with: the cause is in what these say, or leave out.'
        : 'It does not happen again with only the messages of these orders and those that they traded with. Something else had a part in it, such as another order, or a message that was lost.'
    } catch (problem) {
      again = 'It could not be replayed: ' + (problem as Error).message + '.'
    }
    return { again, test: testOf(small, whole, text, t.at) }
  }

  /**
   * The two orders of a trade, those that they traded with, and so on, from LATE before the trade on. Those that
   * waited already begin with what the engine had of them then, so that nothing from before is needed. whole is
   * false if notes since then were left out.
   */
  private caseOf(t: Trade): { small: Case; whole: boolean } {
    const start = Math.max(t.at - LATE, this.from + 1)
    const since = (id: string) => this.notes.get(id)?.notes.filter(n => n.at >= start) ?? []
    const ids = new Set([t.buy, t.sell])
    for (const id of ids) since(id).forEach(n => { if (n.other) ids.add(n.other) }) // also of those that it adds
    const small: Case = { book: { microtimestamp: String(start - 1), bids: [], asks: [] }, messages: [] }
    const all = new Set<Raw>() // a trade is in the notes of both its orders
    let whole = true
    for (const id of ids) {
      const story = this.notes.get(id)
      if (!story) continue
      if (story.outAt >= start) whole = false
      const had = since(id).reduce((has, n) => has - n.more, story.has)
      if (had > 0) (story.side === 'buy' ? small.book.bids : small.book.asks).push([dollars(story.price), amount(had), id])
      since(id).forEach(n => { if (n.raw) all.add(n.raw) })
    }
    for (const { message: [event, data] } of Array.from(all).sort((a, b) => a.n - b.n)) {
      if (event === 'trade') {
        const { buy_order_id, sell_order_id, price_str, amount_str, microtimestamp } = data as TradeEvent
        if (ids.has(String(buy_order_id)) && ids.has(String(sell_order_id))) small.messages.push([event, { buy_order_id, sell_order_id, price_str, amount_str, microtimestamp }])
      } else {
        const { id_str, order_type, order_subtype, price_str, amount_str, amount_traded, microtimestamp } = data as OrderEvent
        small.messages.push([event, { id_str, order_type, order_subtype, price_str, amount_str, amount_traded, microtimestamp }])
      }
    }
    return { small, whole }
  }

  private story(side: string, id: string): string[] {
    const { notes, out } = this.notes.get(id) ?? { notes: [], out: 0 }
    const lines = notes.map(n => '  ' + new Date(n.at / 1000).toISOString().slice(11, 23) + '  ' + n.by.padEnd(8) + '  ' + n.what + ': ' + n.text)
    if (out > 0) lines.splice(oldest(notes), 0, '  ... ' + out + ' left out ...')
    return [side + ' order ' + id, ...lines]
  }

  /** The two orders of a trade, the one that waited first, with their notes from about that time. */
  private orders(t: Trade) {
    const of = (name: string, id: string) => {
      const notes = this.notes.get(id)?.notes ?? []
      return { name, since: notes[0]?.at ?? Infinity, notes: notes.filter(n => Math.abs(n.at - t.at) <= LATE), all: notes }
    }
    const buy = of('buy', t.buy)
    const sell = of('sell', t.sell)
    return sell.since < buy.since ? [sell, buy] : [buy, sell]
  }

  /** Says so if both made a trade of these two orders, but not the same one. */
  private notTheSame(t: Trade): string {
    const buy = this.orders(t).find(o => o.name === 'buy')!
    const sum = (by: By) => buy.notes.reduce((all, n) => all + (n.by === by && n.what === 'trade' && n.other === t.sell ? n.qty : 0), 0)
    const ours = sum('engine')
    const theirs = sum('Bitstamp')
    if (ours === 0 || theirs === 0) return ''
    return ours === theirs
      ? 'Both traded these two orders, and the same amount, but at another price or in other parts.'
      : 'Both traded these two orders, but not the same amount: ' + amount(ours) + ' in the engine, ' + amount(theirs) + ' at Bitstamp.'
  }

  private whyNotThere(t: Trade): string {
    const orders = this.orders(t)
    const same = this.notTheSame(t)
    if (same) return same
    if (orders.every(o => o.notes.some(n => n.by === 'Bitstamp' && n.what !== 'trade' && n.qty === t.qty))) {
      return 'Both orders say at Bitstamp that they traded this amount, but its list of trades does not have the trade.'
    }
    for (const { name, notes } of orders) {
      const gone = notes.find(n => n.by === 'Bitstamp' && n.what === 'went away' && n.qty === 0)
      if (!gone) continue
      const ms = Math.round((gone.at - t.at) / 1000)
      return 'Bitstamp took the ' + name + ' order away without this trade, ' + (ms === 0 ? 'in the same moment.' : Math.abs(ms) + ' ms ' + (ms < 0 ? 'before' : 'after') + ' the engine made it.')
    }
    return 'The messages do not explain it.'
  }

  private whyNotHere(t: Trade): string {
    const same = this.notTheSame(t)
    if (same) return same
    for (const { name, all } of this.orders(t)) {
      const skipped = all.find(n => n.what === 'not given')
      if (skipped) return 'The page did not give the ' + name + ' order to the engine: ' + skipped.text + '.'
      if (!all.some(n => n.by === 'engine' && n.what === 'came')) return 'The engine never had the ' + name + ' order.'
    }
    return 'The messages do not explain it.'
  }
}

/** Gives a case to an engine with an empty book, and says how that went. */
export function replay({ book, messages }: Case, engine: Matcher): Score {
  const score = newScore()
  const mirror = new Mirror(engine, score, () => {})
  mirror.begin(book)
  for (const [event, data] of messages) mirror.take(event, data)
  mirror.settle()
  return score
}

/** A case as a test for feed.test.ts, which fails for as long as the trade differs. */
const testOf = ({ book, messages }: Case, whole: boolean, text: string, at: number) => `  // from the market feed, ${new Date(at / 1000).toISOString()}${whole ? '' : '\n  // not all of it: some notes of these orders were left out'}
  it(${JSON.stringify('does not differ: ' + text)}, () => {
    const score = replay({
      book: ${JSON.stringify(book)},
      messages: [
${messages.map(m => '        ' + JSON.stringify(m) + ',\n').join('')}      ],
    }, new Small())
    expect(score.differences.map(d => d.text)).not.toContain(${JSON.stringify(text)})
  })
`

export type State = 'connecting' | 'live' | 'waiting' | 'off'

/** The connection. It opens again by itself, and then begins with the whole book again. */
export class Connection {
  private socket: WebSocket | null = null
  private timer?: ReturnType<typeof setTimeout>
  private watch?: ReturnType<typeof setInterval>
  private tries = 0
  private heard = 0

  constructor(private readonly on: {
    /** why is the reason when it is waiting to try again. */
    state: (state: State, why?: string) => void
    begin: (book: Snapshot) => void
    event: (event: string, data: OrderEvent | TradeEvent) => void
  }) {}

  open() {
    this.close('connecting')
    const socket = this.socket = new WebSocket('wss://ws.bitstamp.net')
    const early: [string, OrderEvent | TradeEvent][] = []
    let live = false
    let ready = 0
    this.heard = Date.now()
    this.watch = setInterval(() => { if (Date.now() - this.heard > 20000) this.again('nothing came for 20 seconds') }, 5000)
    socket.onopen = () => {
      for (const channel of ['live_orders_btcusd', 'live_trades_btcusd']) socket.send(JSON.stringify({ event: 'bts:subscribe', data: { channel } }))
    }
    socket.onclose = () => { if (this.socket === socket) this.again('the connection closed') }
    socket.onmessage = message => {
      if (this.socket !== socket) return
      this.heard = Date.now()
      const { event, data } = JSON.parse(message.data)
      if (event === 'bts:request_reconnect') this.again('Bitstamp asked for a new connection')
      else if (event === 'bts:subscription_succeeded') {
        if (++ready === 2) start().catch((problem: Error) => { if (this.socket === socket) this.again(problem.message) })
      } else if (!String(event).startsWith('bts:')) {
        if (live) this.on.event(event, data)
        else early.push([event, data])
      }
    }
    // The book comes from another address. What happens meanwhile is kept, and what the book has already is skipped.
    const start = async () => {
      await new Promise(resolve => setTimeout(resolve, 1500))
      const answer = await fetch('https://www.bitstamp.net/api/v2/order_book/btcusd/?group=2', { cache: 'no-store' })
      if (!answer.ok) throw new Error('the order book did not come (' + answer.status + ')')
      const book = await answer.json() as Snapshot
      if (this.socket !== socket) return
      this.on.begin(book)
      live = true
      for (const [event, data] of early) {
        this.on.event(event, data)
        if (this.socket !== socket) return // what came of it closed the connection
      }
      this.tries = 0
      this.on.state('live')
    }
  }

  private again(why: string) {
    const wait = Math.min(30, 2 ** this.tries++)
    this.close('waiting', why)
    this.timer = setTimeout(() => this.open(), wait * 1000)
  }

  close(state: State = 'off', why?: string) {
    clearTimeout(this.timer)
    clearInterval(this.watch)
    const socket = this.socket
    this.socket = null
    socket?.close()
    this.on.state(state, why)
  }
}
