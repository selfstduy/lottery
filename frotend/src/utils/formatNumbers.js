/**
 * 将 print_history.numbers 格式化为客户端样式: 【2,3,5×12注】【3,5,4×44注】
 * 逻辑对齐 new/src/ui/MainWindow.cpp numberCellText
 */

function digitsPerBet(playing) {
  const play = playing || ''
  if (play.includes('复式') || play.includes('胆拖')) return 0
  if (play.includes('猜2D') || play.includes('2D')) return 2
  if (play.includes('1D') || play.includes('一D')) return 1
  if (
    play.includes('单选') ||
    play.includes('直选') ||
    play.includes('组三') ||
    play.includes('组六') ||
    play.includes('组选')
  ) {
    return 3
  }
  return 0
}

export function formatHistoryNumbers(numbers, playing) {
  if (!numbers || !numbers.length) return '-'

  const nums = numbers.map((n) => String(n ?? '').trim())
  const per = digitsPerBet(playing)
  const groups = []

  if (per > 0) {
    for (let i = 0; i + per <= nums.length; i += per + 1) {
      const digits = []
      for (let k = 0; k < per; k++) {
        const v = nums[i + k]
        if (v) digits.push(v)
      }
      if (!digits.length) break
      const qty = (i + per < nums.length && nums[i + per]) ? nums[i + per] : '1'
      groups.push(`【${digits.join(',')}×${qty}注】`)
    }
  } else {
    const poolSlots = (playing || '').startsWith('选') ? 11 : 10
    const qtyIndex = poolSlots
    const pool = []
    for (let i = 0; i < poolSlots && i < nums.length; i++) {
      const v = nums[i]
      if (v) pool.push(v)
    }
    const qty = (nums.length > qtyIndex && nums[qtyIndex]) ? nums[qtyIndex] : '1'
    if (pool.length) {
      groups.push(`【${pool.join(',')}×${qty}注】`)
    }
  }

  return groups.length ? groups.join('') : '-'
}
