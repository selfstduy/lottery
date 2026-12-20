import request from '@/utils/request'

export function getStatsOverview() {
  return request({
    url: '/admin/stats',
    method: 'get'
  })
}

export function getStatsReport(params) {
  return request({
    url: '/admin/stats/report',
    method: 'get',
    params
  })
}

export function fetchWinningNumbers() {
  return request({
    url: '/admin/stats/fetch-winning',
    method: 'post'
  })
}

export function getStatsDetail(params) {
  return request({
    url: '/admin/stats/detail',
    method: 'get',
    params
  })
}
