import request from '@/utils/request'

export function getSystemInfo() {
  return request({
    url: '/admin/system',
    method: 'get'
  })
}

export function updateLoginAddress(loginAddress) {
  return request({
    url: '/admin/system/login-address',
    method: 'put',
    data: {
      login_address: loginAddress
    }
  })
}
