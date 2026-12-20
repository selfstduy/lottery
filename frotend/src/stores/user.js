import { defineStore } from 'pinia'
import { login as loginApi } from '@/api/auth'

export const useUserStore = defineStore('user', {
  state: () => ({
    token: localStorage.getItem('token') || '',
    userInfo: JSON.parse(localStorage.getItem('userInfo') || 'null')
  }),

  getters: {
    isLoggedIn: (state) => !!state.token
  },

    actions: {
    async login(password) {
      try {
        const result = await loginApi(password)
        if (result.code === 200) {
          this.token = result.data.token
          this.userInfo = result.data.userInfo
          localStorage.setItem('token', this.token)
          localStorage.setItem('userInfo', JSON.stringify(this.userInfo))
          return { success: true }
        }
        return { success: false, message: result.message || '登录失败' }
      } catch (error) {
        return { success: false, message: error.message || '登录失败' }
      }
    },

    logout() {
      this.token = ''
      this.userInfo = null
      localStorage.removeItem('token')
      localStorage.removeItem('userInfo')
    }
  }
})
