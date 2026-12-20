<template>
  <div class="login-container">
    <div class="login-box">
      <div class="title">
        <img :src="loginLogo" alt="Chuanqi" class="title-logo" />
      </div>
      <p class="subtitle">Printer 管理后台</p>

      <el-form
        :model="loginForm"
        :rules="rules"
        ref="loginFormRef"
        class="login-form"
        @submit.prevent="handleLogin"
      >
        <el-form-item prop="password">
          <el-input
            v-model="loginForm.password"
            type="password"
            placeholder="请输入管理密码"
            prefix-icon="Lock"
            size="large"
            show-password
            @keydown.enter.prevent="handleLogin"
          />
        </el-form-item>

        <el-button
          type="primary"
          size="large"
          native-type="submit"
          :loading="loading"
          class="login-button"
        >
          登录
        </el-button>
      </el-form>
    </div>
  </div>
</template>

<script setup>
import { ref, reactive } from 'vue'
import { useRouter } from 'vue-router'
import { useUserStore } from '@/stores/user'
import { ElMessage } from 'element-plus'
import loginLogo from '@/assets/images/fengmian.ico'

const router = useRouter()
const userStore = useUserStore()

const loginFormRef = ref(null)
const loading = ref(false)

const loginForm = reactive({
  password: ''
})

const rules = {
  password: [
    { required: true, message: '请输入管理密码', trigger: 'blur' },
    { min: 6, message: '密码长度不能少于6位', trigger: 'blur' }
  ]
}

const handleLogin = async () => {
  if (!loginFormRef.value) return

  await loginFormRef.value.validate(async (valid) => {
    if (!valid) return

    loading.value = true
    try {
      const result = await userStore.login(loginForm.password)

      if (result.success) {
        ElMessage.success('登录成功')
        router.push('/')
      }
    } catch {
      // 错误已在 store 或拦截器中处理
    } finally {
      loading.value = false
    }
  })
}
</script>

<style scoped>
.login-container {
  display: flex;
  justify-content: center;
  align-items: center;
  min-height: 100vh;
  background: #eef1f6;
}

.login-box {
  width: 400px;
  padding: 40px;
  background: white;
  border-radius: 12px;
  box-shadow: 0 8px 32px rgba(0, 0, 0, 0.1);
}

.title {
  display: flex;
  justify-content: center;
  margin-bottom: 8px;
}

.title-logo {
  width: 72px;
  height: 72px;
  object-fit: contain;
}

.subtitle {
  text-align: center;
  font-size: 14px;
  color: #999;
  margin-bottom: 32px;
}

.login-form {
  margin-top: 24px;
}

.login-button {
  width: 100%;
  margin-top: 16px;
}
</style>
