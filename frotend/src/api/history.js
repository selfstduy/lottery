import request from '@/utils/request'

export function getHistoryList(params) {
  return request({
    url: '/admin/history',
    method: 'get',
    params
  })
}

export function getHistoryById(id) {
  return request({
    url: `/admin/history/${id}`,
    method: 'get'
  })
}

export function deleteHistory(id, hard = false) {
  return request({
    url: `/admin/history/${id}`,
    method: 'delete',
    params: { hard }
  })
}
