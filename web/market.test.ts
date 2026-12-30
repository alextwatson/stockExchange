import { readFileSync } from 'node:fs'
import { describe, expect, it } from 'vitest'
import { dollars, Market, readLine } from './market'

const runs = ['auction', 'basic', 'deep', 'immediate', 'large', 'longlines', 'rejects', 'zerobyte']

describe('a run of the engine', () => {
  for (const name of runs) {
    it('leaves the same orders waiting as the engine says: ' + name, () => {
      const [results, rest] = readFileSync('tests/' + name + '.out', 'utf8').split('still waiting:\n')
      const lines = results.trimEnd().split('\n')
      const market = new Market()
      for (const line of lines) {
        const result = readLine(line)
        expect(result, line).not.toBeNull()
        expect(market.apply(result!)).toBe(true)
      }
      const left = market.waiting('sell').concat(market.waiting('buy'))
        .map(o => '  order ' + o.id + ': ' + o.side + ' ' + o.qty + ' at ' + dollars(o.price))
      expect(left.length ? left : ['  none']).toEqual(rest.trimEnd().split('\n'))
      expect(market.seen).toBe(lines.length)
    })
  }
})

describe('a line', () => {
  it('is read in full', () => {
    expect(readLine('#12   trade: 100 at 9.90 (buy order 6, sell order 5)')).toEqual({ n: 12, kind: 'trade', qty: 100, price: 990, buy: 6, sell: 5 })
    expect(readLine('#5 order 5: buy 30 at 10.20 immediate\r')).toEqual({ n: 5, kind: 'order', id: 5, side: 'buy', qty: 30, price: 1020, immediate: true })
    expect(readLine('#7 auction: nothing matched')).toEqual({ n: 7, kind: 'auction', qty: 0, price: 0 })
  })
  it('that is no result gives null', () => {
    for (const text of ['', 'still waiting:', '  order 1: buy 5 at 1.00', '#x', '#3 something else']) expect(readLine(text)).toBeNull()
  })
})

describe('the market', () => {
  const after = (...lines: string[]) => {
    const market = new Market()
    lines.forEach(line => market.apply(readLine(line)!))
    return market
  }
  it('adds up the shares at a price, the best price first', () => {
    const market = after('#1 order 1: buy 10 at 9.00', '#2 order 2: buy 20 at 9.50', '#3 order 3: buy 5 at 9.00', '#4 order 4: sell 7 at 10.00')
    expect(market.levels('buy', 5)).toEqual([{ price: 950, qty: 20, orders: 1 }, { price: 900, qty: 15, orders: 2 }])
    expect(market.levels('buy', 1)).toHaveLength(1)
    expect(market.levels('sell', 5)).toEqual([{ price: 1000, qty: 7, orders: 1 }])
  })
  it('counts results that are repeated after a crash once', () => {
    const lines = ['#1 order 1: sell 10 at 5.00', '#2 order 2: buy 4 at 5.00', '#3   trade: 4 at 5.00 (buy order 2, sell order 1)']
    const market = after(...lines, ...lines)
    expect(market.volume).toBe(4)
    expect(market.waiting('sell')).toEqual([{ id: 1, side: 'sell', qty: 6, price: 500 }])
  })
  it('writes prices as the engine does', () => {
    expect([5, 100, 1005, 123456].map(dollars)).toEqual(['0.05', '1.00', '10.05', '1234.56'])
  })
})
