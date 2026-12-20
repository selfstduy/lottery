import request from '@/utils/request'

export function login(password) {
  return request({
    url: '/admin/auth/login',
    method: 'post',
    data: { password }
  })
}
