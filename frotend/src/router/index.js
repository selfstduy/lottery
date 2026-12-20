import { createRouter, createWebHistory } from 'vue-router'
import { useUserStore } from '@/stores/user'

const router = createRouter({
  history: createWebHistory(import.meta.env.BASE_URL),
  routes: [
    {
      path: '/login',
      name: 'login',
      component: () => import('@/views/Login.vue'),
      meta: { requiresAuth: false }
    },
    {
      path: '/',
      component: () => import('@/components/Layout.vue'),
      redirect: '/dashboard',
      meta: { requiresAuth: true },
      children: [
        {
          path: 'dashboard',
          name: 'dashboard',
          component: () => import('@/views/Dashboard.vue'),
          meta: { title: '仪表盘' }
        },
        {
          path: 'history',
          name: 'history',
          component: () => import('@/views/PrintHistory.vue'),
          meta: { title: '打印历史' }
        },
        {
          path: 'stats',
          name: 'stats',
          component: () => import('@/views/StatsReport.vue'),
          meta: { title: '统计报表' }
        },
        {
          path: 'stats/:machineCode',
          name: 'stats-detail',
          component: () => import('@/views/StatsReportDetail.vue'),
          meta: { title: '统计报表', activeMenu: '/stats' }
        },
        {
          path: 'client-machines',
          name: 'client-machines',
          component: () => import('@/views/ClientMachines.vue'),
          meta: { title: '客户端授权' }
        },
        {
          path: 'system',
          name: 'system',
          component: () => import('@/views/SystemConfig.vue'),
          meta: { title: '系统配置' }
        }
      ]
    }
  ]
})

router.beforeEach((to, from, next) => {
  const userStore = useUserStore()

  if (to.meta.requiresAuth && !userStore.token) {
    next('/login')
  } else if (to.path === '/login' && userStore.token) {
    next('/')
  } else {
    next()
  }
})

export default router
