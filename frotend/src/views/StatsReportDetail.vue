<template>
  <div class="stats-report-detail" v-loading="loading">
    <div class="page-toolbar">
      <button type="button" class="back-btn" @click="goBack" aria-label="返回统计报表">
        <el-icon :size="18"><ArrowLeft /></el-icon>
      </button>
      <span v-if="detailData.client_note" class="client-label">{{ detailData.client_note }}</span>
    </div>

    <el-descriptions :column="2" border size="small" class="client-info">
      <el-descriptions-item label="客户端">{{ detailData.client_note || '—' }}</el-descriptions-item>
      <el-descriptions-item label="机器码">{{ detailData.machine_code || '—' }}</el-descriptions-item>
    </el-descriptions>

    <el-row :gutter="20" class="summary-row">
      <el-col :span="6">
        <el-statistic title="总票数" :value="summary.count" />
      </el-col>
      <el-col :span="6">
        <el-statistic title="总销量(元)" :value="summary.saleYuan" :precision="2" />
      </el-col>
      <el-col :span="6">
        <el-statistic title="总中奖赔付" :value="summary.compensationYuan" :precision="2" />
      </el-col>
      <el-col :span="6">
        <el-statistic title="总结余额" :value="summary.balanceYuan" :precision="2" />
      </el-col>
    </el-row>

    <el-table
      :data="detailData.periods"
      border
      stripe
      style="width: 100%; margin-top: 20px"
      table-layout="fixed"
    >
      <el-table-column prop="code" label="期号" min-width="110" />
      <el-table-column prop="count" label="票数" min-width="70" />
      <el-table-column label="当期销量(元)" min-width="120">
        <template #default="{ row }">
          {{ (row.sale_amount_fen / 100).toFixed(2) }}
        </template>
      </el-table-column>
      <el-table-column label="开奖号" min-width="100">
        <template #default="{ row }">
          <span v-if="row.winning_number" class="winning-text">
            {{ formatWinningNumber(row.winning_number) }}
          </span>
          <span v-else class="no-data-text">—</span>
        </template>
      </el-table-column>
      <el-table-column label="中奖总赔付额" min-width="130">
        <template #default="{ row }">
          <span v-if="row.total_compensation_fen > 0" class="compensation-text">
            {{ (row.total_compensation_fen / 100).toFixed(2) }} 元
          </span>
          <span v-else class="no-data-text">—</span>
        </template>
      </el-table-column>
    </el-table>
  </div>
</template>

<script setup>
import { ref, computed, onMounted } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { ArrowLeft } from '@element-plus/icons-vue'
import { ElMessage } from 'element-plus'
import { getStatsDetail } from '@/api/stats'

const route = useRoute()
const router = useRouter()

const loading = ref(false)
const detailData = ref({ machine_code: '', client_note: '', periods: [] })

const formatWinningNumber = (value) => (value || '').replace(/,/g, '')

const buildFilterQuery = () => {
  const q = route.query
  const query = {}
  if (q.code_start) query.code_start = q.code_start
  if (q.code_end) query.code_end = q.code_end
  if (q.zhanghao_id) query.zhanghao_id = q.zhanghao_id
  if (q.combination_type) query.combination_type = q.combination_type
  if (q.list_mc) query.list_mc = q.list_mc
  return query
}

const buildDetailParams = () => ({
  machine_code: route.params.machineCode,
  code_start: route.query.code_start || undefined,
  code_end: route.query.code_end || undefined,
  zhanghao_id: route.query.zhanghao_id || undefined,
  combination_type: route.query.combination_type || undefined
})

const summary = computed(() => {
  const periods = detailData.value.periods || []
  const count = periods.reduce((sum, row) => sum + (row.count || 0), 0)
  const saleFen = periods.reduce((sum, row) => sum + (row.sale_amount_fen || 0), 0)
  const compensationFen = periods.reduce((sum, row) => sum + (row.total_compensation_fen || 0), 0)
  return {
    count,
    saleYuan: saleFen / 100,
    compensationYuan: compensationFen / 100,
    balanceYuan: (saleFen - compensationFen) / 100
  }
})

const goBack = () => {
  router.push({ name: 'stats', query: buildFilterQuery() })
}

const fetchDetail = async () => {
  if (!route.params.machineCode) {
    ElMessage.error('缺少客户端参数')
    goBack()
    return
  }

  loading.value = true
  detailData.value = {
    machine_code: route.params.machineCode,
    client_note: route.query.client_note || '',
    periods: []
  }

  try {
    const res = await getStatsDetail(buildDetailParams())
    if (res.code === 200) {
      detailData.value = res.data
    } else {
      ElMessage.error(res.message || '获取详情失败')
    }
  } catch {
    ElMessage.error('请求失败')
  } finally {
    loading.value = false
  }
}

onMounted(fetchDetail)
</script>

<style scoped>
.stats-report-detail {
  padding: 20px;
  background: #fff;
  border-radius: 4px;
  min-height: calc(100vh - 140px);
}

.page-toolbar {
  display: flex;
  align-items: center;
  gap: 12px;
  margin-bottom: 16px;
}

.back-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 36px;
  height: 36px;
  padding: 0;
  border: 1px solid #dcdfe6;
  border-radius: 4px;
  background: #fff;
  color: #606266;
  cursor: pointer;
  transition: border-color 0.2s, color 0.2s, background 0.2s;
}

.back-btn:hover {
  border-color: #409eff;
  color: #409eff;
  background: #ecf5ff;
}

.client-label {
  font-size: 16px;
  font-weight: 500;
  color: #303133;
}

.client-info {
  margin-bottom: 8px;
}

.summary-row {
  margin-top: 16px;
  margin-bottom: 4px;
}

.winning-text {
  font-weight: 500;
  color: #303133;
}

.compensation-text {
  font-weight: bold;
  color: #e6a23c;
}

.no-data-text {
  color: #c0c4cc;
}
</style>
