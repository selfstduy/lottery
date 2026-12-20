<template>
  <div class="dashboard">
    <el-row :gutter="20">
      <el-col :span="6">
        <el-card class="stat-card">
          <div class="stat-content">
            <div class="stat-icon stat-icon-blue">
              <el-icon :size="32" color="#409eff"><Document /></el-icon>
            </div>
            <div class="stat-info">
              <div class="stat-value">{{ stats.totalRecords }}</div>
              <div class="stat-label">总记录数</div>
            </div>
          </div>
        </el-card>
      </el-col>

      <el-col :span="6">
        <el-card class="stat-card">
          <div class="stat-content">
            <div class="stat-icon stat-icon-red">
              <el-icon :size="32" color="#f56c6c"><Money /></el-icon>
            </div>
            <div class="stat-info">
              <div class="stat-value">{{ formatPrice(stats.totalPrice) }}</div>
              <div class="stat-label">总销售额(元)</div>
            </div>
          </div>
        </el-card>
      </el-col>

      <el-col :span="6">
        <el-card class="stat-card">
          <div class="stat-content">
            <div class="stat-icon stat-icon-gray">
              <el-icon :size="32" color="#909399"><Calendar /></el-icon>
            </div>
            <div class="stat-info">
              <div class="stat-value">{{ stats.todayNew }}</div>
              <div class="stat-label">今日新增</div>
            </div>
          </div>
        </el-card>
      </el-col>

      <el-col :span="6">
        <el-card class="stat-card">
          <div class="stat-content">
            <div class="stat-icon stat-icon-green">
              <el-icon :size="32" color="#67c23a"><Tickets /></el-icon>
            </div>
            <div class="stat-info">
              <div class="stat-value">{{ stats.totalCodes }}</div>
              <div class="stat-label">期号数</div>
            </div>
          </div>
        </el-card>
      </el-col>
    </el-row>

    <div class="welcome-content" style="margin-top: 20px;">
      <p>本系统用于管理 chuanqi客户端的彩票数据和机器授权。</p>
      <p>可在「打印历史」中查看和删除记录，在「统计报表」中按期号汇总销售数据。</p>
    </div>
  </div>
</template>

<script setup>
import { ref, onMounted } from 'vue'
import { getStatsOverview } from '@/api/stats'

const stats = ref({
  totalRecords: 0,
  totalPrice: 0,
  todayNew: 0,
  totalCodes: 0
})

const formatPrice = (fen) => {
  return (Number(fen || 0) / 100).toLocaleString('zh-CN', {
    minimumFractionDigits: 2,
    maximumFractionDigits: 2
  })
}

onMounted(async () => {
  try {
    const result = await getStatsOverview()
    if (result.code === 200) {
      stats.value = result.data
    }
  } catch (error) {
    console.error('获取统计数据失败:', error)
  }
})
</script>

<style scoped>
.dashboard {
  padding: 20px;
}

.stat-card {
  transition: all 0.3s;
}

.stat-card:hover {
  transform: translateY(-4px);
  box-shadow: 0 4px 12px rgba(0, 0, 0, 0.15);
}

.stat-content {
  display: flex;
  align-items: center;
  gap: 16px;
}

.stat-icon {
  width: 64px;
  height: 64px;
  border-radius: 8px;
  display: flex;
  align-items: center;
  justify-content: center;
}

.stat-icon-blue { background: #ecf5ff; }
.stat-icon-red { background: #fef0f0; }
.stat-icon-gray { background: #f4f4f5; }
.stat-icon-green { background: #f0f9ff; }

.stat-info {
  flex: 1;
}

.stat-value {
  font-size: 28px;
  font-weight: bold;
  color: #333;
  margin-bottom: 4px;
}

.stat-label {
  font-size: 14px;
  color: #999;
}

.welcome-content {
  line-height: 2;
  color: #666;
}
</style>
