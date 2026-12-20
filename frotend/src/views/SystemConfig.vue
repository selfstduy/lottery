<template>
  <div class="system-config" v-loading="loading">
      <el-descriptions v-if="info" :column="2" border>
        <el-descriptions-item label="服务版本">{{ info.service_version }}</el-descriptions-item>
        <el-descriptions-item label="账号ID">{{ info.account_zhanghao_id }}</el-descriptions-item>
        <el-descriptions-item label="账号名称">{{ info.account_notes }}</el-descriptions-item>
        <el-descriptions-item label="登录地址" :span="2">
          <div class="editable-row">
            <template v-if="editingAddress">
              <el-input
                v-model="addressForm"
                size="small"
                maxlength="255"
                class="address-input"
              />
              <el-button type="primary" link :loading="savingAddress" @click="saveAddress">保存</el-button>
              <el-button link :disabled="savingAddress" @click="cancelEditAddress">取消</el-button>
            </template>
            <template v-else>
              <span>{{ info.login_address }}</span>
              <el-button type="primary" link @click="startEditAddress">编辑</el-button>
            </template>
          </div>
        </el-descriptions-item>
        <el-descriptions-item label="校验机器码">
          <el-tag :type="info.require_machine_code ? 'success' : 'info'">
            {{ info.require_machine_code ? '开启' : '关闭' }}
          </el-tag>
        </el-descriptions-item>
        <el-descriptions-item label="校验 Secret">
          <el-tag :type="info.require_secret ? 'success' : 'info'">
            {{ info.require_secret ? '开启' : '关闭' }}
          </el-tag>
        </el-descriptions-item>
        <el-descriptions-item label="云端地址" :span="2">{{ info.upstream_base_url }}</el-descriptions-item>
        <el-descriptions-item label="统计透传">
          {{ info.tongji_passthrough ? '开启' : '关闭' }}
        </el-descriptions-item>
        <el-descriptions-item label="历史透传">
          {{ info.huoqu_passthrough ? '开启' : '关闭' }}
        </el-descriptions-item>
        <el-descriptions-item label="登录透传">
          {{ info.login_passthrough ? '开启' : '关闭' }}
        </el-descriptions-item>
        <el-descriptions-item label="兜底透传">
          {{ info.fallback_passthrough ? '开启' : '关闭' }}
        </el-descriptions-item>
      </el-descriptions>
  </div>
</template>

<script setup>
import { ref, onMounted } from 'vue'
import { getSystemInfo, updateLoginAddress } from '@/api/system'
import { ElMessage } from 'element-plus'

const loading = ref(false)
const info = ref(null)
const editingAddress = ref(false)
const savingAddress = ref(false)
const addressForm = ref('')

async function loadSystemInfo() {
  loading.value = true
  try {
    const result = await getSystemInfo()
    if (result.code === 200) {
      info.value = result.data
    }
  } catch (error) {
    ElMessage.error('获取系统配置失败')
  } finally {
    loading.value = false
  }
}

function startEditAddress() {
  addressForm.value = info.value?.login_address || ''
  editingAddress.value = true
}

function cancelEditAddress() {
  editingAddress.value = false
  addressForm.value = ''
}

async function saveAddress() {
  const address = addressForm.value.trim()
  if (!address) {
    ElMessage.warning('登录地址不能为空')
    return
  }
  savingAddress.value = true
  try {
    const result = await updateLoginAddress(address)
    if (result.code === 200) {
      info.value.login_address = result.data.login_address
      editingAddress.value = false
      ElMessage.success('登录地址已保存')
    }
  } catch (error) {
    ElMessage.error('保存登录地址失败')
  } finally {
    savingAddress.value = false
  }
}

onMounted(loadSystemInfo)
</script>

<style scoped>
.system-config {
  padding: 20px;
}

.editable-row {
  display: flex;
  align-items: center;
  gap: 8px;
}

.address-input {
  max-width: 520px;
}

</style>
