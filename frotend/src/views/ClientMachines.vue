<template>
  <div class="client-machines">
      <el-form :inline="true" class="filter-form">
        <el-form-item label="状态">
          <el-select v-model="status" clearable placeholder="全部" style="width: 140px" @change="fetchData">
            <el-option label="待授权" value="pending" />
            <el-option label="已授权" value="approved" />
          </el-select>
        </el-form-item>
        <el-form-item>
          <el-button type="primary" @click="fetchData">刷新</el-button>
        </el-form-item>
      </el-form>

      <el-table :data="tableData" v-loading="loading" border stripe>
        <el-table-column prop="machine_code" label="机器码" min-width="280" show-overflow-tooltip />
        <el-table-column label="备注" min-width="180">
          <template #default="{ row }">
            <el-input
              v-model="row.note"
              size="small"
              maxlength="50"
              placeholder="请输入设备标识"
              @change="handleSaveNote(row)"
            />
          </template>
        </el-table-column>
        <el-table-column label="状态" width="100">
          <template #default="{ row }">
            <el-tag :type="row.status === 'approved' ? 'success' : 'warning'">
              {{ row.status === 'approved' ? '已授权' : '待授权' }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column label="首次出现" width="170">
          <template #default="{ row }">{{ formatDate(row.first_seen_at) }}</template>
        </el-table-column>
        <el-table-column label="最近请求" width="170">
          <template #default="{ row }">{{ formatDate(row.last_seen_at) }}</template>
        </el-table-column>
        <el-table-column prop="last_endpoint" label="最近接口" min-width="180" show-overflow-tooltip />
        <el-table-column prop="last_reason" label="最近原因" min-width="260" show-overflow-tooltip />
        <el-table-column label="操作" width="160" fixed="right">
          <template #default="{ row }">
            <el-button
              v-if="row.status !== 'approved'"
              type="primary"
              size="small"
              @click="handleApprove(row)"
            >
              授权
            </el-button>
            <el-button
              v-else
              type="warning"
              size="small"
              @click="handleRevoke(row)"
            >
              取消授权
            </el-button>
          </template>
        </el-table-column>
      </el-table>
  </div>
</template>

<script setup>
import { onMounted, ref } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import {
  approveClientMachine,
  getClientMachines,
  revokeClientMachine,
  updateClientMachineNote
} from '@/api/clientMachines'

const loading = ref(false)
const tableData = ref([])
const status = ref('')

const formatDate = (value) => {
  if (!value) return '-'
  const date = new Date(value)
  if (Number.isNaN(date.getTime())) return '-'
  return date.toLocaleString('zh-CN', {
    hour12: false,
    timeZone: 'Asia/Shanghai'
  })
}

const fetchData = async () => {
  loading.value = true
  try {
    const result = await getClientMachines({
      status: status.value || undefined
    })
    if (result.code === 200) {
      tableData.value = result.data || []
    }
  } catch (error) {
    ElMessage.error('获取机器码列表失败')
  } finally {
    loading.value = false
  }
}

const handleApprove = async (row) => {
  await ElMessageBox.confirm(`确定授权机器码 ${row.machine_code} 吗？`, '授权确认', {
    confirmButtonText: '授权',
    cancelButtonText: '取消',
    type: 'warning'
  })
  const result = await approveClientMachine(row.machine_code)
  if (result.code === 200) {
    ElMessage.success('授权成功')
    fetchData()
  }
}

const handleSaveNote = async (row) => {
  const result = await updateClientMachineNote(row.machine_code, row.note)
  if (result.code === 200) {
    row.note = result.data.note
    ElMessage.success('备注已保存')
  }
}

const handleRevoke = async (row) => {
  await ElMessageBox.confirm(`确定取消授权机器码 ${row.machine_code} 吗？`, '取消授权', {
    confirmButtonText: '确定',
    cancelButtonText: '取消',
    type: 'warning'
  })
  const result = await revokeClientMachine(row.machine_code)
  if (result.code === 200) {
    ElMessage.success('已取消授权')
    fetchData()
  }
}

onMounted(fetchData)
</script>

<style scoped>
.client-machines {
  padding: 20px;
}

.filter-form {
  margin-bottom: 8px;
}
</style>
