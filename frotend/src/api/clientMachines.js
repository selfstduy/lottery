import request from '@/utils/request'

export function getClientMachines(params = {}) {
  return request({
    url: '/admin/client-machines',
    method: 'get',
    params
  })
}

export function approveClientMachine(machineCode) {
  return request({
    url: `/admin/client-machines/${encodeURIComponent(machineCode)}/approve`,
    method: 'post'
  })
}

export function revokeClientMachine(machineCode) {
  return request({
    url: `/admin/client-machines/${encodeURIComponent(machineCode)}/revoke`,
    method: 'post'
  })
}

export function updateClientMachineNote(machineCode, note) {
  return request({
    url: `/admin/client-machines/${encodeURIComponent(machineCode)}/note`,
    method: 'post',
    data: { note }
  })
}
