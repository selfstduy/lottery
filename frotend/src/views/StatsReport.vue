<template>
  <div class="stats-report">
      <el-form :inline="true" :model="searchForm" class="search-form">
        <el-form-item label="客户端">
          <el-select
            v-model="searchForm.machine_code"
            clearable
            filterable
            placeholder="全部"
            style="width: 180px"
          >
            <el-option
              v-for="item in clientOptions"
              :key="item.machine_code"
              :label="item.note || item.machine_code"
              :value="item.machine_code"
            />
          </el-select>
        </el-form-item>
        <el-form-item label="起始期号">
          <el-input v-model="searchForm.code_start" placeholder="如 2026140" clearable />
        </el-form-item>
        <el-form-item label="结束期号">
          <el-input v-model="searchForm.code_end" placeholder="如 2026150" clearable />
        </el-form-item>
        <el-form-item label="账号ID">
          <el-input v-model="searchForm.zhanghao_id" placeholder="全部" clearable />
        </el-form-item>
        <el-form-item label="类型">
          <el-select v-model="searchForm.combination_type" placeholder="全部" clearable style="width: 100px">
            <el-option label="散票" value="0" />
            <el-option label="合买" value="1" />
          </el-select>
        </el-form-item>
        <el-form-item>
          <el-button type="primary" @click="handleSearch">查询</el-button>
          <el-button @click="handleReset">重置</el-button>
          <el-button type="success" :loading="fetching" @click="handleFetchWinning">自动获取开奖号</el-button>
        </el-form-item>
      </el-form>

      <el-row :gutter="20" class="summary-row">
        <el-col :span="6">
          <el-statistic title="总票数" :value="summary.total_count" />
        </el-col>
        <el-col :span="6">
          <el-statistic title="总销量(元)" :value="totalAmountYuan" :precision="2" />
        </el-col>
        <el-col :span="6">
          <el-statistic title="总中奖赔付" :value="totalCompensationYuan" :precision="2" />
        </el-col>
        <el-col :span="6">
          <el-statistic title="总结余额" :value="totalBalanceYuan" :precision="2" />
        </el-col>
      </el-row>

      <el-table
        :data="summary.by_client"
        v-loading="loading"
        border
        stripe
        style="width: 100%; margin-top: 20px"
        table-layout="fixed"
      >
        <el-table-column prop="client_note" label="客户端" min-width="120" show-overflow-tooltip />
        <el-table-column prop="count" label="票数" min-width="70" />
        <el-table-column label="当期销量(元)" min-width="120">
          <template #default="{ row }">
            {{ (row.price / 100).toFixed(2) }}
          </template>
        </el-table-column>
        <el-table-column prop="zhu" label="注数" min-width="70" />
        <el-table-column label="中奖总赔付额" min-width="130">
          <template #default="{ row }">
            <span v-if="row.total_compensation_fen > 0" class="compensation-text">
              {{ (row.total_compensation_fen / 100).toFixed(2) }} 元
            </span>
            <span v-else class="no-data-text">—</span>
          </template>
        </el-table-column>
        <el-table-column label="详情" width="70" fixed="right">
          <template #default="{ row }">
            <el-button size="small" link type="primary" @click="openDetail(row)">详情</el-button>
          </template>
        </el-table-column>
      </el-table>
  </div>
</template>

<script setup>
import { ref, reactive, computed, onMounted } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { getStatsReport, fetchWinningNumbers } from '@/api/stats'
import { getClientMachines } from '@/api/clientMachines'
import { ElMessage } from 'element-plus'

const route = useRoute()
const router = useRouter()

const loading = ref(false)
const fetching = ref(false)
const clientOptions = ref([])

const searchForm = reactive({
  machine_code: '',
  code_start: '',
  code_end: '',
  zhanghao_id: '',
  combination_type: ''
})

const summary = ref({
  total_count: 0,
  total_price: 0,
  total_zhu: 0,
  by_client: []
})

const totalAmountYuan = computed(() => summary.value.total_price / 100)

const totalCompensationYuan = computed(() => {
  const totalFen = (summary.value.by_client || []).reduce(
    (sum, row) => sum + (row.total_compensation_fen || 0),
    0
  )
  return totalFen / 100
})

const totalBalanceYuan = computed(() => totalAmountYuan.value - totalCompensationYuan.value)

const buildQueryParams = () => ({
  machine_code: searchForm.machine_code || undefined,
  code_start: searchForm.code_start || undefined,
  code_end: searchForm.code_end || undefined,
  zhanghao_id: searchForm.zhanghao_id || undefined,
  combination_type: searchForm.combination_type || undefined
})

const buildListRouteQuery = () => {
  const query = {}
  if (searchForm.machine_code) query.list_mc = searchForm.machine_code
  if (searchForm.code_start) query.code_start = searchForm.code_start
  if (searchForm.code_end) query.code_end = searchForm.code_end
  if (searchForm.zhanghao_id) query.zhanghao_id = searchForm.zhanghao_id
  if (searchForm.combination_type) query.combination_type = searchForm.combination_type
  return query
}

const restoreSearchFromQuery = () => {
  const q = route.query
  searchForm.machine_code = q.list_mc || ''
  searchForm.code_start = q.code_start || ''
  searchForm.code_end = q.code_end || ''
  searchForm.zhanghao_id = q.zhanghao_id || ''
  searchForm.combination_type = q.combination_type || ''
}

const loadClientOptions = async () => {
  try {
    const result = await getClientMachines()
    if (result.code === 200) {
      clientOptions.value = result.data || []
    }
  } catch {
    ElMessage.error('获取客户端列表失败')
  }
}

onMounted(async () => {
  restoreSearchFromQuery()
  await loadClientOptions()
  fetchData()
})

const fetchData = async () => {
  loading.value = true
  try {
    const result = await getStatsReport(buildQueryParams())
    if (result.code === 200) {
      summary.value = {
        total_count: result.data.total_count || 0,
        total_price: result.data.total_price || 0,
        total_zhu: result.data.total_zhu || 0,
        by_client: result.data.by_client || []
      }
    }
  } catch {
    ElMessage.error('获取统计报表失败')
  } finally {
    loading.value = false
  }
}

const openDetail = (row) => {
  router.push({
    name: 'stats-detail',
    params: { machineCode: row.machine_code },
    query: {
      ...buildListRouteQuery(),
      client_note: row.client_note || ''
    }
  })
}

const handleSearch = () => fetchData()

const handleReset = () => {
  searchForm.machine_code = ''
  searchForm.code_start = ''
  searchForm.code_end = ''
  searchForm.zhanghao_id = ''
  searchForm.combination_type = ''
  fetchData()
}

const handleFetchWinning = async () => {
  fetching.value = true
  try {
    const res = await fetchWinningNumbers()
    if (res.code === 200) {
      const status = res.data?.status
      const msg = res.data?.message || '开奖号已更新'
      if (status === 'api_failed') {
        ElMessage.warning(msg)
      } else if (status === 'ok') {
        ElMessage.success(msg)
      } else {
        ElMessage.info(msg)
      }
      if (status !== 'api_failed') {
        fetchData()
      }
    } else {
      ElMessage.error(res.message || '获取失败')
    }
  } catch {
    ElMessage.error('请求失败')
  } finally {
    fetching.value = false
  }
}
</script>

<style scoped>
.stats-report {
  padding: 20px;
}

.search-form {
  margin-bottom: 20px;
}

.summary-row {
  margin-top: 8px;
  margin-bottom: 4px;
}

.compensation-text {
  font-weight: bold;
  color: #e6a23c;
}

.no-data-text {
  color: #c0c4cc;
}
</style>
