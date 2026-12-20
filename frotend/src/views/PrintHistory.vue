<template>
  <div class="print-history">
      <el-form :inline="true" :model="searchForm" class="search-form">
        <el-form-item label="客户端">
          <el-select
            v-model="searchForm.machine_code"
            placeholder="全部客户端"
            clearable
            filterable
            style="width: 150px"
          >
            <el-option
              v-for="item in clientOptions"
              :key="item.machine_code"
              :label="item.note || item.machine_code"
              :value="item.machine_code"
            />
          </el-select>
        </el-form-item>

        <el-form-item label="期号">
          <el-input v-model="searchForm.code" placeholder="请输入期号" clearable />
        </el-form-item>

        <el-form-item label="账号ID">
          <el-input v-model="searchForm.zhanghao_id" placeholder="请输入账号ID" clearable />
        </el-form-item>

        <el-form-item label="玩法">
          <el-input v-model="searchForm.playing" placeholder="请输入玩法" clearable />
        </el-form-item>

        <el-form-item label="类型">
          <el-select v-model="searchForm.combination_type" placeholder="全部" clearable style="width: 120px">
            <el-option label="散票" value="0" />
            <el-option label="合买" value="1" />
          </el-select>
        </el-form-item>

        <el-form-item>
          <el-button type="primary" @click="handleSearch">搜索</el-button>
          <el-button @click="handleReset">重置</el-button>
        </el-form-item>
      </el-form>

      <el-table :data="tableData" v-loading="loading" border stripe>
        <el-table-column prop="serial_number" label="流水号" width="80" />
        <el-table-column prop="client_note" label="客户端" width="130" show-overflow-tooltip />
        <el-table-column prop="playing" label="玩法" width="120" />
        <el-table-column label="金额" width="100">
          <template #default="{ row }">
            {{ formatPriceYuan(row.price) }}
          </template>
        </el-table-column>
        <el-table-column prop="code" label="期号" width="100" />
        <el-table-column prop="zhanghao_id" label="账号ID" width="90" />
        <el-table-column prop="ticket_code" label="票码" min-width="180" show-overflow-tooltip />
        <el-table-column label="销售时间" width="170">
          <template #default="{ row }">
            {{ formatDate(row.sale_time) }}
          </template>
        </el-table-column>
        <el-table-column label="类型" width="80">
          <template #default="{ row }">
            <el-tag :type="row.combination_type === '1' ? 'warning' : 'info'">
              {{ row.combination_type === '1' ? '合买' : '散票' }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column label="操作" width="150" fixed="right">
          <template #default="{ row }">
            <el-button type="primary" size="small" @click="handleView(row)">详情</el-button>
            <el-button type="danger" size="small" @click="handleDelete(row)">删除</el-button>
          </template>
        </el-table-column>
      </el-table>

      <el-pagination
        v-model:current-page="pagination.pageNum"
        v-model:page-size="pagination.pageSize"
        :total="pagination.total"
        :page-sizes="[10, 20, 50, 100]"
        layout="total, sizes, prev, pager, next, jumper"
        @size-change="fetchData"
        @current-change="fetchData"
        class="pagination"
      />

    <el-dialog v-model="detailVisible" title="打印详情" width="640px">
      <el-descriptions v-if="detailRow" :column="2" border>
        <el-descriptions-item label="ID">{{ detailRow.id }}</el-descriptions-item>
        <el-descriptions-item label="流水号">{{ detailRow.serial_number }}</el-descriptions-item>
        <el-descriptions-item label="客户端">{{ detailRow.client_note || '-' }}</el-descriptions-item>
        <el-descriptions-item label="玩法">{{ detailRow.playing }}</el-descriptions-item>
        <el-descriptions-item label="金额">{{ formatPriceYuan(detailRow.price) }} 元</el-descriptions-item>
        <el-descriptions-item label="期号">{{ detailRow.code }}</el-descriptions-item>
        <el-descriptions-item label="账号ID">{{ detailRow.zhanghao_id }}</el-descriptions-item>
        <el-descriptions-item label="票码" :span="2">{{ detailRow.ticket_code }}</el-descriptions-item>
        <el-descriptions-item label="校验码" :span="2">{{ detailRow.string_code }}</el-descriptions-item>
        <el-descriptions-item label="组合ID" :span="2">{{ detailRow.combination_id }}</el-descriptions-item>
        <el-descriptions-item label="销售时间">{{ formatDate(detailRow.sale_time) }}</el-descriptions-item>
        <el-descriptions-item label="机器码">{{ detailRow.machine_code }}</el-descriptions-item>
        <el-descriptions-item label="号码" :span="2">
          <span class="numbers-text">{{ formatHistoryNumbers(detailRow.numbers, detailRow.playing) }}</span>
        </el-descriptions-item>
        <el-descriptions-item label="备注" :span="2">{{ detailRow.notes || '-' }}</el-descriptions-item>
      </el-descriptions>
    </el-dialog>
  </div>
</template>

<script setup>
import { ref, reactive, onMounted } from 'vue'
import { getHistoryList, deleteHistory } from '@/api/history'
import { getClientMachines } from '@/api/clientMachines'
import { formatHistoryNumbers } from '@/utils/formatNumbers'
import { ElMessage, ElMessageBox } from 'element-plus'

const loading = ref(false)
const detailVisible = ref(false)
const detailRow = ref(null)

const searchForm = reactive({
  machine_code: '',
  code: '',
  zhanghao_id: '',
  playing: '',
  combination_type: ''
})

const pagination = reactive({
  pageNum: 1,
  pageSize: 10,
  total: 0
})

const tableData = ref([])
const clientOptions = ref([])

onMounted(async () => {
  await fetchClientOptions()
  fetchData()
})

const fetchClientOptions = async () => {
  try {
    const result = await getClientMachines()
    if (result.code === 200) {
      clientOptions.value = result.data || []
    }
  } catch (error) {
    ElMessage.error('获取客户端列表失败')
  }
}

const fetchData = async () => {
  loading.value = true
  try {
    const result = await getHistoryList({
      pageNum: pagination.pageNum,
      pageSize: pagination.pageSize,
      machine_code: searchForm.machine_code || undefined,
      code: searchForm.code || undefined,
      zhanghao_id: searchForm.zhanghao_id || undefined,
      playing: searchForm.playing || undefined,
      combination_type: searchForm.combination_type || undefined
    })

    if (result.code === 200) {
      tableData.value = result.data.records || []
      pagination.total = result.data.total || 0
    }
  } catch (error) {
    ElMessage.error('获取打印历史失败')
  } finally {
    loading.value = false
  }
}

const handleSearch = () => {
  pagination.pageNum = 1
  fetchData()
}

const handleReset = () => {
  searchForm.machine_code = ''
  searchForm.code = ''
  searchForm.zhanghao_id = ''
  searchForm.playing = ''
  searchForm.combination_type = ''
  pagination.pageNum = 1
  fetchData()
}

const handleView = (row) => {
  detailRow.value = row
  detailVisible.value = true
}

const handleDelete = async (row) => {
  try {
    await ElMessageBox.confirm('确定要删除该打印记录吗？', '警告', {
      confirmButtonText: '确定',
      cancelButtonText: '取消',
      type: 'warning'
    })

    const result = await deleteHistory(row.id)
    if (result.code === 200) {
      ElMessage.success('删除成功')
      fetchData()
    }
  } catch (error) {
    if (error !== 'cancel') {
      ElMessage.error('删除失败')
    }
  }
}

const formatDate = (dateStr) => {
  if (!dateStr) return '-'
  return new Date(dateStr).toLocaleString('zh-CN')
}

const formatPriceYuan = (fen) => {
  return (Number(fen || 0) / 100).toFixed(2)
}
</script>

<style scoped>
.print-history {
  padding: 20px;
}

.search-form {
  margin-bottom: 20px;
}

.pagination {
  margin-top: 20px;
  display: flex;
  justify-content: flex-end;
}

.numbers-text {
  line-height: 1.6;
  word-break: break-all;
}
</style>
