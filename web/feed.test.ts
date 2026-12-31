import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { Connection, Mirror, newScore, replay, type Matcher, type OrderEvent, type Snapshot, type TradeEvent } from './feed'
import { dollars, type Side } from './market'

// A small exchange with the rules of the engine, that prints as it does: the engine itself needs the page.
class Small implements Matcher {
  readonly waiting: { id: number; side: Side; qty: number; price: number }[] = []
  readonly got: string[] = []
  last: string[] = [] // what it printed
  private id = 0
  private n = 0
  best(side: Side) { return this.line(side)[0]?.price ?? 0 }
  fills(side: Side, price: number, qty: number) {
    return this.line(side === 'buy' ? 'sell' : 'buy').filter(o => side === 'buy' ? o.price <= price : o.price >= price).reduce((sum, o) => sum + o.qty, 0) >= qty
  }
  private line(side: Side) {
    return this.waiting.filter(o => o.side === side && o.qty > 0).sort((a, b) => (side === 'buy' ? b.price - a.price : a.price - b.price) || a.id - b.id)
  }
  run(commands: string) {
    const out: string[] = []
    const say = (text: string) => out.push('#' + ++this.n + ' ' + text)
    for (const command of commands.trimEnd().split('\n')) {
      this.got.push(command)
      const [what, a, b, now] = command.split(' ')
      if (what === 'OPEN') say('market open')
      else if (what === 'CANCEL') {
        const o = this.waiting.find(w => w.id === Number(a) && w.qty > 0)!
        say('cancelled order ' + o.id + ': ' + o.qty + ' shares')
        o.qty = 0
      } else {
        const side: Side = what === 'BUY' ? 'buy' : 'sell'
        const o = { id: ++this.id, side, qty: Number(a), price: Math.round(Number(b) * 100) }
        say('order ' + o.id + ': ' + side + ' ' + o.qty + ' at ' + dollars(o.price) + (now ? ' immediate' : ''))
        for (const other of this.line(side === 'buy' ? 'sell' : 'buy')) {
          if (o.qty === 0 || (side === 'buy' ? other.price > o.price : other.price < o.price)) break
          const qty = Math.min(o.qty, other.qty)
          o.qty -= qty
          other.qty -= qty
          say('  trade: ' + qty + ' at ' + dollars(other.price) + ' (buy order ' + (side === 'buy' ? o : other).id + ', sell order ' + (side === 'buy' ? other : o).id + ')')
        }
        if (o.qty > 0 && now) say('cancelled order ' + o.id + ': ' + o.qty + ' shares')
        else if (o.qty > 0) this.waiting.push(o)
      }
    }
    this.last = out
    return out.join('\n') + '\n'
  }
}

const book: Snapshot = { microtimestamp: '1000', bids: [['99.00', '1.00000000', '12'], ['99.00', '2.00000000', '11']], asks: [['101.00', '0.50000000', '13'], ['102.00', '1.00000000', '14']] }

function begin(from = book, spare?: () => Matcher) {
  const engine = new Small()
  const score = newScore()
  const mirror = new Mirror(engine, score, () => {}, spare)
  mirror.begin(from)
  const order = (at: number, id: string, side: Side, amount: string, price: string, subtype = 0): [string, OrderEvent] =>
    ['order_created', { id_str: id, order_type: side === 'buy' ? 0 : 1, order_subtype: subtype, price_str: price, amount_str: amount, amount_traded: '0', microtimestamp: String(at) }]
  return {
    engine, score, mirror,
    create: (...a: Parameters<typeof order>) => mirror.take(...order(...a)),
    remove: (at: number, id: string) => mirror.take('order_deleted', { ...order(at, id, 'buy', '1', '1')[1] }),
    trade: (at: number, buy: number, sell: number, amount: string, price: string) =>
      mirror.take('trade', { buy_order_id: buy, sell_order_id: sell, amount_str: amount, price_str: price, microtimestamp: String(at) } as TradeEvent),
    /** A little later, when all of a moment is there. */
    later: (at: number) => mirror.take('order_deleted', { ...order(at, 'nobody', 'buy', '1', '1')[1] }),
  }
}
const lines = (e: Small) => e.waiting.filter(o => o.qty > 0).map(o => o.side + ' ' + o.qty + ' at ' + dollars(o.price))

describe('the mirror', () => {
  it('begins with the whole book, the oldest order first', () => {
    const { engine } = begin()
    expect(engine.got).toEqual(['OPEN', 'BUY 200000000 99.00', 'BUY 100000000 99.00', 'SELL 50000000 101.00', 'SELL 100000000 102.00'])
  })

  it('agrees on an order that trades with several, in whichever order the news comes', () => {
    const t = begin()
    t.trade(2000, 20, 13, '0.50000000', '101.00')
    t.create(2000, '20', 'buy', '0.70000000', '102.00', 4)
    t.trade(2000, 20, 14, '0.20000000', '102.00')
    t.remove(2000, '20')
    expect(t.score.agree).toBe(0) // more of this moment may come
    t.later(2001)
    expect(t.score).toMatchObject({ agree: 2, differ: 0, moved: 0, orders: 1 })
    expect(lines(t.engine)).toEqual(['buy 200000000 at 99.00', 'buy 100000000 at 99.00', 'sell 80000000 at 102.00'])
  })

  it('lets a post-only order wait, or go away if it would trade', () => {
    const t = begin()
    t.create(2000, '20', 'buy', '1.00000000', '101.00', 5)
    t.create(2001, '21', 'buy', '1.00000000', '100.99', 5)
    t.create(2002, '22', 'sell', '1.00000000', '100.99', 5)
    t.remove(2003, '20')
    expect(lines(t.engine).slice(4)).toEqual(['buy 100000000 at 100.99'])
    t.later(9e9)
    expect(t.score).toMatchObject({ agree: 0, differ: 0, orders: 3 })
  })

  it('takes a market order, which has no real price', () => {
    const t = begin()
    t.create(2000, '20', 'buy', '1.00000000', '999999999.00', 2)
    t.trade(2000, 20, 13, '0.50000000', '101.00')
    t.trade(2000, 20, 14, '0.50000000', '102.00')
    t.create(3000, '21', 'sell', '0.10000000', '0.00', 2)
    t.trade(3000, 11, 21, '0.10000000', '99.00')
    t.later(3001)
    expect(t.score).toMatchObject({ agree: 3, differ: 0 })
  })

  // as Bitstamp sent them, but for the numbers
  it('takes a market order for a sum of dollars, whose amount comes only as it trades', () => {
    const t = begin()
    const news = (event: string, traded: string, price: string) => t.mirror.take(event, { id_str: '20', order_type: 0, order_subtype: 1, price_str: price, amount_str: '0', amount_traded: traded, microtimestamp: '2000' })
    t.trade(2000, 20, 13, '0.50000000', '101.00')
    t.trade(2000, 20, 14, '0.20000000', '102.00')
    news('order_created', '0', '999999999.00')
    news('order_changed', '0.50000000', '101.00')
    t.remove(2000, '13')
    news('order_changed', '0.20000000', '102.00')
    news('order_deleted', '0', '102.00')
    t.later(9e9)
    expect(t.score).toMatchObject({ agree: 2, differ: 0, orders: 1 })
    expect(lines(t.engine).slice(2)).toEqual(['sell 80000000 at 102.00'])
  })

  // The real messages. The page gave such an order to the engine as it came, and again as it traded.
  it('gives a market order to sell to the engine once, as it comes with its amount', () => {
    const engine = new Small()
    const score = replay({
      book: {"microtimestamp":"1798680731000000","bids":[],"asks":[]},
      messages: [
        ["order_created",{"id_str":"2088328219525121","order_type":0,"order_subtype":5,"price_str":"51170.10","amount_str":"0.08397000","amount_traded":"0","microtimestamp":"1798680731377000"}],
        ["trade",{"buy_order_id":2088328219525121,"sell_order_id":2088328219795457,"price_str":"51170.10","amount_str":"0.00372814","microtimestamp":"1798680731443000"}],
        ["order_created",{"id_str":"2088328219795457","order_type":1,"order_subtype":1,"price_str":"0","amount_str":"0.00372814","amount_traded":"0","microtimestamp":"1798680731443000"}],
        ["order_deleted",{"id_str":"2088328219795457","order_type":1,"order_subtype":1,"price_str":"51170.10","amount_str":"0","amount_traded":"0.00372814","microtimestamp":"1798680731443000"}],
        ["order_changed",{"id_str":"2088328219525121","order_type":0,"order_subtype":5,"price_str":"51170.10","amount_str":"0.08024186","amount_traded":"0.00372814","microtimestamp":"1798680731443000"}],
      ],
    }, engine)
    expect(score).toMatchObject({ agree: 1, differ: 0, orders: 2 })
    expect(lines(engine)).toEqual(['buy 8024186 at 51170.10'])
  })

  // the amounts and prices of 2026-12-31 at 16:00:58, UTC
  it('does so too when it trades at several prices', () => {
    const t = begin({ microtimestamp: '1000', bids: [['49570.00', '0.00000484', '11'], ['49569.00', '0.00040147', '12'], ['49567.48', '0.00200741', '13']], asks: [] })
    const news = (event: string, price: string, left: string, traded: string) => t.mirror.take(event, { id_str: '20', order_type: 1, order_subtype: 1, price_str: price, amount_str: left, amount_traded: traded, microtimestamp: '2000' })
    news('order_created', '0', '0.00100296', '0')
    t.trade(2000, 11, 20, '0.00000484', '49570.00')
    news('order_changed', '49570.00', '0.00099812', '0.00000484')
    t.trade(2000, 12, 20, '0.00040147', '49569.00')
    news('order_changed', '49569.00', '0.00059665', '0.00040147')
    t.trade(2000, 13, 20, '0.00059665', '49567.48')
    news('order_deleted', '49567.48', '0', '0.00059665')
    t.later(9e9)
    expect(t.score).toMatchObject({ agree: 3, differ: 0, orders: 1 })
    expect(lines(t.engine)).toEqual(['buy 141076 at 49567.48'])
  })

  it('keeps no order for a sum of dollars once it has gone', () => {
    const t = begin()
    const news = (event: string, left: string, traded: string) => t.mirror.take(event, { id_str: '20', order_type: 0, order_subtype: 1, price_str: '101.00', amount_str: left, amount_traded: traded, microtimestamp: '2000' })
    news('order_created', '0', '0')
    news('order_deleted', '0', '0.10000000') // its only trade can come with this
    t.trade(2000, 20, 13, '0.10000000', '101.00')
    news('order_deleted', '0', '0.10000000')
    t.later(9e9)
    expect(t.score).toMatchObject({ agree: 1, differ: 0 })
    expect(lines(t.engine).slice(2)).toEqual(['sell 40000000 at 101.00', 'sell 100000000 at 102.00'])
  })

  it('gives the engine what is left of an order that moved to another price', () => {
    const t = begin()
    const moved = { id_str: '20', order_type: 0, order_subtype: 5, price_str: '100.00', amount_str: '0.00154221', amount_at_create: '0.01609769', amount_traded: '0', microtimestamp: '2000' }
    t.mirror.take('order_created', moved)
    expect(lines(t.engine).slice(4)).toEqual(['buy 154221 at 100.00'])
  })

  it('splits an order that is too large for the engine, and puts its trades together again', () => {
    const t = begin()
    t.create(2000, '20', 'sell', '25.00000000', '100.00')
    expect(lines(t.engine).slice(4)).toEqual(['sell 1000000000 at 100.00', 'sell 1000000000 at 100.00', 'sell 500000000 at 100.00'])
    t.create(3000, '21', 'buy', '12.00000000', '100.00')
    t.trade(3000, 21, 20, '12.00000000', '100.00')
    t.later(3001)
    expect(t.score).toMatchObject({ agree: 1, differ: 0 })
    t.remove(4000, '20')
    expect(lines(t.engine)).toHaveLength(4)
  })

  it('skips what the book has already, and orders that it does not know', () => {
    const t = begin()
    t.create(900, '12', 'buy', '1.00000000', '99.00')
    t.create(1000, '9', 'buy', '1.00000000', '99.00')
    t.create(1100, '12', 'buy', '1.00000000', '99.00')
    t.remove(1200, '7')
    expect(t.engine.got).toHaveLength(5)
  })

  it('counts a trade that only one of them made, after a while', () => {
    const t = begin()
    t.create(2000, '20', 'buy', '0.10000000', '101.00')
    t.trade(3000, 11, 30, '0.20000000', '99.00')
    t.later(3001 + 2e6)
    expect(t.score.differ).toBe(0)
    t.later(3001 + 3e6)
    expect(t.score).toMatchObject({ agree: 0, differ: 2 })
    expect(t.score.differences.map(d => d.text)).toEqual(['Only in the engine: 0.10000000 at 101.00, buy order 20, sell order 13', 'Only at Bitstamp: 0.20000000 at 99.00, buy order 11, sell order 30'])
  })

  it('gives a fill-or-kill order to the engine only if it trades in full', () => {
    const t = begin()
    t.create(2000, '20', 'buy', '1.60000000', '102.00', 6)
    t.remove(2000, '20')
    t.create(2001, '21', 'buy', '0.60000000', '101.50', 20)
    t.create(2002, '22', 'sell', '3.00000001', '99.00', 6)
    expect(t.engine.got).toHaveLength(5)
    t.create(3000, '23', 'buy', '1.50000000', '102.00', 6)
    t.trade(3000, 23, 13, '0.50000000', '101.00')
    t.trade(3000, 23, 14, '1.00000000', '102.00')
    t.later(9e9)
    expect(t.score).toMatchObject({ agree: 2, differ: 0, orders: 4 })
  })

  it('counts what is not compared yet when it ends, and no trade twice', () => {
    const t = begin()
    t.create(2000, '20', 'buy', '0.10000000', '101.00')
    t.trade(2000, 20, 13, '0.10000000', '101.00') // agrees, but its moment is not over
    t.trade(2100, 11, 30, '0.20000000', '99.00')
    t.trade(2200, 11, 31, '0.20000000', '99.00')
    t.create(2300, '32', 'sell', '0.30000000', '99.00')
    t.mirror.end()
    expect(t.score).toMatchObject({ agree: 1, differ: 0, open: 3 })
    t.mirror.end()
    expect(t.score.open).toBe(3)
  })

  it('a trade of another amount or price is no agreement', () => {
    const t = begin()
    t.create(2000, '20', 'buy', '0.10000000', '101.00')
    t.trade(2000, 20, 13, '0.10000001', '101.00')
    t.later(9e9)
    expect(t.score).toMatchObject({ agree: 0, differ: 2 })
  })
})

describe('the history of a trade that differs', () => {
  const news = (t: ReturnType<typeof begin>, event: string, at: number, id: string, side: Side, kind: number, price: string, left: string, traded: string) =>
    t.mirror.take(event, { id_str: id, order_type: side === 'buy' ? 0 : 1, order_subtype: kind, price_str: price, amount_str: left, amount_traded: traded, microtimestamp: String(at) })
  const why = (t: ReturnType<typeof begin>) => { t.later(9e6); return t.score.differences.map(d => d.why) }

  // as Bitstamp sent it on 2026-12-30, but for the numbers and the prices
  it('says that both orders traded, when only the list of trades leaves it out', () => {
    const t = begin()
    news(t, 'order_created', 200000, '20', 'sell', 5, '100.44', '0.02000000', '0')
    news(t, 'order_created', 204000, '21', 'buy', 4, '100.83', '0.20000000', '0')
    news(t, 'order_changed', 204000, '21', 'buy', 4, '100.44', '0.18000000', '0.02000000')
    news(t, 'order_deleted', 204000, '20', 'sell', 5, '100.44', '0', '0.02000000')
    news(t, 'order_deleted', 204000, '21', 'buy', 4, '100.83', '0.18000000', '0')
    expect(why(t)).toEqual(['Both orders say at Bitstamp that they traded this amount, but its list of trades does not have the trade.'])
    expect(t.score).toMatchObject({ agree: 0, differ: 1 })
    expect(t.score.differences[0].history.split('\n')).toEqual([
      'Only in the engine: 0.02000000 at 100.44, buy order 21, sell order 20',
      t.score.differences[0].why,
      'Buy order 21',
      '  00:00:00.204  Bitstamp  came: buy 0.20000000 at 100.83, kind 4',
      '  00:00:00.204  engine    came: as order 6: buy 0.20000000 at 100.83, now or never',
      '  00:00:00.204  engine    trade: 0.02000000 at 100.44 with 20',
      '  00:00:00.204  engine    cancelled: order 6, 0.18000000 left',
      '  00:00:00.204  Bitstamp  changed: 0.18000000 left at 100.44, 0.02000000 traded',
      '  00:00:00.204  Bitstamp  went away: 0.18000000 left at 100.83, 0 traded',
      'Sell order 20',
      '  00:00:00.200  Bitstamp  came: sell 0.02000000 at 100.44, kind 5',
      '  00:00:00.200  engine    came: as order 5: sell 0.02000000 at 100.44',
      '  00:00:00.204  engine    trade: 0.02000000 at 100.44 with 21',
      '  00:00:00.204  Bitstamp  went away: 0 left at 100.44, 0.02000000 traded',
      'Times are in UTC.',
    ])
  })

  it('says which order went away without the trade, and when', () => {
    const t = begin()
    news(t, 'order_created', 100000, '20', 'sell', 0, '100.00', '0.30000000', '0')
    news(t, 'order_created', 205000, '21', 'buy', 0, '100.00', '0.30000000', '0')
    news(t, 'order_deleted', 207000, '20', 'sell', 0, '100.00', '0.30000000', '0')
    expect(why(t)).toEqual(['Bitstamp took the sell order away without this trade, 2 ms after the engine made it.'])
  })

  it('looks at the order that waited first, also if it is of the book', () => {
    const t = begin()
    news(t, 'order_created', 5000, '21', 'buy', 0, '101.00', '0.10000000', '0')
    news(t, 'order_deleted', 5000, '21', 'buy', 0, '101.00', '0.10000000', '0')
    news(t, 'order_deleted', 5000, '13', 'sell', 0, '101.00', '0.50000000', '0')
    expect(why(t)).toEqual(['Bitstamp took the sell order away without this trade, in the same moment.'])
    expect(t.score.differences[0].history).toContain('with the book: sell 0.50000000 at 101.00')
  })

  it('says when both made it, with another amount or at another price', () => {
    const t = begin()
    t.create(5000, '20', 'buy', '0.20000000', '101.00', 4)
    t.trade(5000, 20, 13, '0.10000000', '101.00')
    t.create(6000, '21', 'buy', '0.10000000', '101.00', 4)
    t.trade(6000, 21, 13, '0.10000000', '100.50')
    const other = 'Both traded these two orders, but not the same amount: 0.20000000 in the engine, 0.10000000 at Bitstamp.'
    const price = 'Both traded these two orders, and the same amount, but at another price or in other parts.'
    expect(why(t).sort()).toEqual([price, price, other, other])
  })

  it('says why the engine could not make a trade', () => {
    const t = begin()
    t.create(5000, '20', 'buy', '0.10000000', '101.00', 5)
    t.trade(5000, 20, 13, '0.10000000', '101.00')
    t.trade(6000, 11, 30, '0.10000000', '99.00')
    t.trade(7000, 11, 14, '0.10000000', '99.00')
    expect(why(t)).toEqual(['The messages do not explain it.', 'The engine never had the sell order.', 'The page did not give the buy order to the engine: it is post-only, and would trade at once.'])
  })

  it('says so when nothing explains it', () => {
    const t = begin()
    t.create(5000, '20', 'buy', '0.10000000', '101.00')
    expect(why(t)).toEqual(['The messages do not explain it.'])
  })

  it('forgets orders that are gone, and keeps those that wait', () => {
    const t = begin()
    for (let i = 0; i < 5000; i++) {
      t.create(1e6 + i * 1e5, 'x' + i, 'buy', '0.10000000', '98.00')
      t.remove(1e6 + i * 1e5 + 10, 'x' + i)
    }
    expect(t.mirror.noted).toBeLessThan(250)
    expect(t.mirror.noted).toBeGreaterThan(4)
  })

  it('leaves out old notes of an order with many, says so, and still knows that the engine has it', () => {
    const t = begin()
    for (let i = 0; i < 500; i++) news(t, 'order_changed', 1e6 * (i + 1), '13', 'sell', 0, '101.00', '0.5', '0')
    t.trade(501e6, 11, 13, '0.10000000', '101.00') // only at Bitstamp
    t.later(505e6)
    expect(t.score.differences.map(d => d.why)).toEqual(['The messages do not explain it.'])
    const lines = t.score.differences[0].history.split('\n')
    const sell = lines.slice(lines.indexOf('Sell order 13') + 1, -1)
    expect(sell).toHaveLength(41)
    expect(sell[0]).toContain('Bitstamp  came: with the book')
    expect(sell[1]).toContain('engine    came: as order 3')
    expect(sell[2]).toBe('  ... 463 left out ...')
    expect(sell[3]).toContain('00:07:44.000  Bitstamp  changed')
    expect(sell[40]).toContain('trade: 0.10000000 at 101.00 with 11')
  })

  it('keeps all notes from about the time of a mismatch, so that the amounts are right', () => {
    const t = begin()
    t.create(1000000, '20', 'sell', '9.00000000', '100.00')
    for (let i = 0; i < 60; i++) {
      t.create(2000000 + i, String(100 + i), 'buy', '0.01000000', '100.00', 4)
      t.trade(2000000 + i, 100 + i, 20, '0.01000000', '100.00')
    }
    t.create(2000000, '99', 'buy', '0.02000000', '100.00', 4)
    t.trade(2000000, 99, 20, '0.01000000', '100.00')
    for (let i = 0; i < 60; i++) t.trade(2000100 + i, 100 + i, 20, '0', '100.00')
    const said = why(t).filter(text => text.includes('not the same amount'))
    expect(new Set(said)).toEqual(new Set(['Both traded these two orders, but not the same amount: 0.02000000 in the engine, 0.01000000 at Bitstamp.']))
  })

  it('takes no message that it does not know', () => {
    const t = begin()
    news(t, 'constructor', 5000, '20', 'buy', 0, '99.00', '1', '0')
    expect(t.mirror.noted).toBe(4)
  })
})

describe('the replay of a trade that differs', () => {
  const AGAIN = 'It happens again with only the messages'
  const NOT = 'It does not happen again with only the messages'
  const again = (t: ReturnType<typeof begin>) => { t.later(9e9); return t.score.differences.map(d => d.history.split('\n')[2]) }

  /** Runs a copied test as it is, and gives why it failed, or ''. */
  function run(text: string): string {
    let name = ''
    let failed = ''
    new Function('it', 'expect', 'replay', 'Small', text)((is: string, test: () => void) => {
      name = is
      try { test() } catch (problem) { failed = String((problem as Error).message) }
    }, expect, replay, Small)
    expect(name).toContain('does not differ: Only')
    return failed
  }

  it('says that it happens again, and gives a test that fails for it', () => {
    const t = begin(book, () => new Small())
    t.create(2000, '30', 'sell', '1.00000000', '105.00') // has no part in it
    t.create(3000, '20', 'sell', '0.30000000', '100.00')
    t.create(4000, '21', 'buy', '0.30000000', '100.00')
    t.remove(4000, '20')
    expect(again(t)).toEqual([expect.stringContaining(AGAIN)])
    const { test, text } = t.score.differences[0]
    expect(test).toContain('it("does not differ: ' + text + '"')
    expect(test).toContain('// from the market feed, 1970-01-01T00:00:00.004Z')
    expect(test).not.toContain('"30"')
    expect(run(test)).toContain(text.slice(0, 30)) // the message is cut short
    // once Bitstamp has that trade too, the same test passes
    const trade = { buy_order_id: 21, sell_order_id: 20, price_str: '100.00', amount_str: '0.30000000', microtimestamp: '4000' }
    expect(run(test.replace('      ],\n    }, new', '        ["trade",' + JSON.stringify(trade) + '],\n      ],\n    }, new'))).toBe('')
  })

  it('has all that differ, and the line of orders at the price of each', () => {
    const t = begin(book, () => new Small())
    t.create(1500, '15', 'buy', '0.25000000', '99.00')
    for (let i = 0; i < 25; i++) t.create(2000 + i, String(100 + i), 'sell', '0.01000000', '99.00', 4) // Bitstamp leaves all of these out
    t.later(9e9)
    expect([t.score.differ, t.score.differences.length]).toEqual([25, 25])
    const line = (n: number) => { const all = t.score.differences[n].history.split('\n'); return all.slice(all.findIndex(text => text.startsWith('In the engine at'))) }
    expect(line(24)).toEqual(['In the engine at 99.00 just before the trade, the first in line first', '  buy   2.00000000  order 11', '  buy   1.00000000  order 12', '  buy   0.25000000  order 15', '  sell  0.01000000  order 100', 'Times are in UTC.'])
    expect(line(0)[1]).toBe('  buy   1.76000000  order 11')
  })

  it('has the orders that waited from the start, and those that the two traded with', () => {
    const t = begin(book, () => new Small())
    t.create(3000, '20', 'buy', '0.80000000', '102.00', 4) // 0.5 from 13, and 0.3 from 14, which Bitstamp leaves out
    t.trade(3000, 20, 13, '0.50000000', '101.00')
    expect(again(t)).toEqual([expect.stringContaining(AGAIN)])
    const { test, text } = t.score.differences[0]
    expect(text).toBe('Only in the engine: 0.30000000 at 102.00, buy order 20, sell order 14')
    expect(test).toContain('"asks":[["102.00","1.00000000","14"],["101.00","0.50000000","13"]]')
    expect(test).toContain('"bids":[]')
    expect(run(test)).toContain(text.slice(0, 30))
  })

  it('says that it does not happen again when another order had a part in it', () => {
    const t = begin(book, () => new Small())
    // The page keeps the post-only order from the engine, as it would trade with 13. Without 13 it does not.
    t.create(3000, '20', 'buy', '0.40000000', '101.00', 5)
    t.create(4000, '31', 'sell', '0.40000000', '101.00')
    t.trade(4000, 20, 31, '0.40000000', '101.00')
    expect(again(t)).toEqual([expect.stringContaining(NOT)])
    expect(t.score.differences[0].text).toContain('Only at Bitstamp')
    expect(run(t.score.differences[0].test)).toBe('')
  })

  // The amounts that the engine had left are what counts, not how they came to be.
  it('begins with what was left of an order that traded long before', () => {
    const t = begin(book, () => new Small())
    t.create(1e6, '50', 'sell', '1.00000000', '100.00')
    t.create(2e6, '60', 'buy', '0.60000000', '100.00', 4)
    t.trade(2e6, 60, 50, '0.60000000', '100.00')
    t.remove(2e6, '60')
    for (let s = 3; s < 32; s++) t.later(s * 1e6)
    expect(t.mirror.notesOf('60')).toBe(0) // it has forgotten 60
    t.create(32e6, '90', 'buy', '0.50000000', '100.00', 4) // gets 0.4, which Bitstamp leaves out
    expect(again(t)).toEqual([expect.stringContaining(AGAIN)])
    const { test, text } = t.score.differences[0]
    expect(text).toContain('0.40000000 at 100.00')
    expect(test).toContain('"asks":[["100.00","0.40000000","50"]]')
    expect(run(test)).toContain(text.slice(0, 30))
  })

  it('replays an order with more than 40 notes, just before and long before', () => {
    for (const gap of [2e6, 30e6]) {
      const t = begin(book, () => new Small())
      t.create(1e6, '50', 'sell', '12.00000000', '100.00') // two orders in the engine
      for (let i = 0; i < 30; i++) {
        t.create(2e6 + i, String(100 + i), 'buy', '0.35000000', '100.00', 4)
        t.trade(2e6 + i, 100 + i, 50, '0.35000000', '100.00')
        t.remove(2e6 + i, String(100 + i))
      }
      t.later(2e6 + 100)
      t.create(2e6 + gap, '90', 'buy', '2.00000000', '100.00', 4) // gets the last 1.5
      t.later(2e6 + gap + 1)
      expect(again(t)).toEqual([expect.stringContaining(AGAIN)])
      expect(t.score.differences[0].text).toContain('1.50000000 at 100.00')
      expect(run(t.score.differences[0].test)).toContain('Only in the engine')
    }
  })

  it('says so when it no longer has all that the replay needs', () => {
    const t = begin(book, () => new Small())
    t.create(2e6, '20', 'buy', '0.10000000', '101.00', 4)
    for (let i = 0; i < 60; i++) t.mirror.take('order_changed', { id_str: '13', order_type: 1, order_subtype: 0, price_str: '101.00', amount_str: '0.4', amount_traded: '0', microtimestamp: String(2e6 + i) })
    t.remove(60e6, '13') // nothing came for a minute
    expect(again(t)).toEqual(['It could not be replayed as it was, as some notes of these orders were left out.'])
    expect(t.score.differences[0].test).toContain('// not all of it')
    expect(run(t.score.differences[0].test)).toContain('Only in the engine')
  })

  it('writes a test that no id can break', () => {
    const t = begin(book, () => new Small())
    t.create(3000, "1'+alert(1)+'\"\\", 'buy', '0.10000000', '101.00')
    expect(again(t)).toEqual([expect.stringContaining(AGAIN)])
    expect(run(t.score.differences[0].test)).toContain('Only in the engine')
  })

  // Trades at random, where Bitstamp's message for one in ten is lost: the cause is always in the orders themselves.
  it('finds each lost message again, whatever the orders did before', () => {
    let seed = 7
    const random = (n: number) => { seed = (seed * 48271) % 2147483647; return seed % n }
    const t = begin({ microtimestamp: '1000', bids: [], asks: [] }, () => new Small())
    let lost = 0
    let n = 0
    let at = 1e6
    for (let id = 1; id <= 1500; id++) {
      at += random(20) === 0 ? 15e6 : random(400000)
      if (random(5) === 0) t.remove(at, String(1 + random(id)))
      const before = t.engine.got.length
      t.create(at + 1, String(id), random(2) ? 'buy' : 'sell', '0.' + (1 + random(90)) + '000000', (95 + random(11)) + '.00', random(3) ? 0 : 4)
      expect(t.engine.got.length).toBe(before + 1)
      for (const line of t.engine.last) {
        const m = /trade: (\d+) at (\S+) \(buy order (\d+), sell order (\d+)\)/.exec(line)
        if (!m) continue
        if (random(10) === 0) lost++
        else t.trade(at + 1, Number(m[3]), Number(m[4]), (Number(m[1]) / 1e8).toFixed(8), m[2])
        n++
      }
      // each is looked at as it comes, while it is the latest
      if (t.score.differences.length > 0) expect(t.score.differences[0].history.split('\n')[2]).toContain(AGAIN)
    }
    t.later(at + 9e9)
    expect(n).toBeGreaterThan(500)
    expect(t.score.differ).toBe(lost)
    expect(t.score.agree).toBe(n - lost)
    expect(t.score.differences.map(d => d.history.split('\n')[2]).filter(line => !line.startsWith(AGAIN))).toEqual([])
  })

  it('goes on when the second engine fails', () => {
    const t = begin(book, () => { throw new Error('the second engine did not start') })
    t.create(3000, '20', 'buy', '0.10000000', '101.00')
    expect(again(t)).toEqual(['It could not be replayed: the second engine did not start.'])
    expect(run(t.score.differences[0].test)).toContain('Only in the engine')
    t.create(9.1e9, '21', 'buy', '0.10000000', '101.00')
    t.trade(9.1e9, 21, 13, '0.10000000', '101.00')
    t.later(9.2e9)
    expect(t.score).toMatchObject({ agree: 1, differ: 1 })
  })

  it('has no test without a second engine, and no replay in the history', () => {
    const t = begin()
    t.create(3000, '20', 'buy', '0.10000000', '101.00')
    t.later(9e9)
    expect(t.score.differences[0].test).toBe('')
    expect(t.score.differences[0].history).not.toContain('happen')
  })
})

describe('the connection', () => {
  const sockets: Socket[] = []
  class Socket {
    onopen = () => {}
    onclose = () => {}
    onmessage = (_: { data: string }) => {}
    sent: string[] = []
    closed = false
    constructor(readonly url: string) { sockets.push(this) }
    send(text: string) { this.sent.push(text) }
    close() { this.closed = true }
    say(event: string, data: object = {}) { this.onmessage({ data: JSON.stringify({ event, data }) }) }
    subscribed() { this.onopen(); this.say('bts:subscription_succeeded'); this.say('bts:subscription_succeeded') }
  }
  let heard: string[]
  let answer: () => Promise<unknown>
  let link: Connection
  let onEvent: (name: string) => void
  let onBegin: () => void

  beforeEach(() => {
    vi.useFakeTimers()
    sockets.length = 0
    heard = []
    onEvent = onBegin = () => {}
    answer = async () => ({ ok: true, json: async () => book })
    vi.stubGlobal('WebSocket', Socket)
    vi.stubGlobal('fetch', () => answer())
    link = new Connection({
      state: (state, why) => heard.push(why ? state + ': ' + why : state),
      begin: () => { heard.push('book'); onBegin() },
      event: (event, data) => { heard.push(event + ' ' + (data as OrderEvent).id_str); onEvent(event) },
    })
  })
  afterEach(() => {
    link.close()
    vi.unstubAllGlobals()
    vi.useRealTimers()
  })

  it('keeps what comes before the book, and gives it after', async () => {
    link.open()
    sockets[0].subscribed()
    expect(sockets[0].sent).toHaveLength(2)
    sockets[0].say('order_created', { id_str: '1' })
    await vi.advanceTimersByTimeAsync(1500)
    sockets[0].say('order_deleted', { id_str: '1' })
    expect(heard).toEqual(['connecting', 'book', 'order_created 1', 'live', 'order_deleted 1'])
  })

  it('connects again after a close, and waits longer each time', async () => {
    link.open()
    sockets[0].onclose()
    expect(heard).toEqual(['connecting', 'waiting: the connection closed'])
    await vi.advanceTimersByTimeAsync(1000)
    expect(sockets).toHaveLength(2)
    sockets[1].onclose()
    await vi.advanceTimersByTimeAsync(1000)
    expect(sockets).toHaveLength(2)
    await vi.advanceTimersByTimeAsync(1000)
    expect(sockets).toHaveLength(3)
    sockets[0].say('order_created', { id_str: 'old' })
    expect(heard.join()).not.toContain('old')
  })

  it('connects again when nothing comes, and not once it is closed', async () => {
    link.open()
    await vi.advanceTimersByTimeAsync(27000)
    expect(heard).toContain('waiting: nothing came for 20 seconds')
    expect(sockets.length).toBeGreaterThan(1)
    link.close()
    const before = sockets.length
    await vi.advanceTimersByTimeAsync(120000)
    expect(sockets).toHaveLength(before)
    expect(heard[heard.length - 1]).toBe('off')
  })

  it('stays closed when an event that waited for the book closes it', async () => {
    onEvent = () => link.close()
    link.open()
    sockets[0].subscribed()
    sockets[0].say('order_created', { id_str: '1' })
    sockets[0].say('order_created', { id_str: '2' })
    await vi.advanceTimersByTimeAsync(60000)
    expect(heard).toEqual(['connecting', 'book', 'order_created 1', 'off'])
    expect(sockets).toHaveLength(1)
  })

  it('says why it could not begin', async () => {
    onBegin = () => { throw new Error('the engine is out of memory') }
    link.open()
    sockets[0].subscribed()
    await vi.advanceTimersByTimeAsync(1500)
    expect(heard[heard.length - 1]).toBe('waiting: the engine is out of memory')
    answer = async () => ({ ok: false, status: 429 })
    await vi.advanceTimersByTimeAsync(1000)
    sockets[1].subscribed()
    await vi.advanceTimersByTimeAsync(1500)
    expect(heard[heard.length - 1]).toBe('waiting: the order book did not come (429)')
  })
})
