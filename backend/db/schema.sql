-- !!! AUTO-GENERATED from app/models.py via scripts/init_db.py --dump
-- !!! 不要手改, 改 app/models.py 后重新生成。

SET NAMES utf8mb4;


CREATE TABLE print_history (
	id BIGINT NOT NULL AUTO_INCREMENT,
	server_id VARCHAR(32) NOT NULL COMMENT '服务器内部主键 ID',
	machine_code VARCHAR(64) NOT NULL COMMENT '设备机器码',
	zhanghao_id VARCHAR(32) NOT NULL COMMENT '账号 id',
	zhanghao_appid VARCHAR(64) NOT NULL COMMENT '账号 appid',
	ticket_code VARCHAR(64) NOT NULL COMMENT '票码 4 段 hex',
	string_code VARCHAR(64) NOT NULL COMMENT '字符校验码 7 段',
	cash_price VARCHAR(32) NOT NULL COMMENT '兑奖金额',
	winning_numbers VARCHAR(255) NOT NULL COMMENT '开奖号码原文',
	print_type VARCHAR(8) NOT NULL COMMENT '打印类型',
	serial_number VARCHAR(16) NOT NULL COMMENT '主页 ''流水号'' 列',
	sale_time DATETIME NOT NULL COMMENT '主页 ''时间'' 列',
	create_time DATETIME NOT NULL COMMENT '服务端创建时间',
	update_time DATETIME NOT NULL COMMENT '服务端更新时间',
	playing VARCHAR(64) NOT NULL COMMENT '主页 ''玩法'' 列, 如 3D单选/3D组选/合买...',
	price VARCHAR(32) NOT NULL COMMENT '主页 ''金额'' 列, 服务端是字符串',
	code VARCHAR(16) NOT NULL COMMENT '销售期 / 期号',
	combination_type VARCHAR(8) NOT NULL COMMENT '组合类型(0/1/...)',
	combination_id VARCHAR(64) NOT NULL COMMENT '组合id DB_/LB_xxxx',
	combination_share VARCHAR(32) NOT NULL COMMENT '主页 ''已卖'' 列',
	combination_price VARCHAR(32) NOT NULL COMMENT '组合价格(仅某些记录有)',
	combination_mun VARCHAR(32) NOT NULL COMMENT '组合份数(仅某些记录有)',
	activity VARCHAR(64) NOT NULL COMMENT '活动',
	notes VARCHAR(255) NOT NULL COMMENT '备注',
	calculate VARCHAR(8) NOT NULL COMMENT '是否参与计算',
	numbers JSON NOT NULL COMMENT '号码数组(长度<=31)',
	delete_type VARCHAR(8) NOT NULL COMMENT '删除类型',
	raw_json JSON COMMENT '完整原始 json 行备份',
	created_at DATETIME NOT NULL,
	PRIMARY KEY (id),
	UNIQUE (combination_id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE INDEX idx_mc_code_saletime ON print_history (machine_code, code, sale_time);
CREATE INDEX idx_mc_zhanghao ON print_history (machine_code, zhanghao_id);
CREATE INDEX ix_print_history_server_id ON print_history (server_id);
