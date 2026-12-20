# 彩票打印管理

- `backend/`：FastAPI 服务。从 `.env.example` 创建 `.env` 并填入本部署专用的密码和密钥。`SECRET_KEY` 和 `ADMIN_JWT_SECRET` 各用不同的随机值（至少 32 个字符）。准备 MySQL 后，运行 `pip install -r requirements.txt` 与 `python -m app.main`。
- `frotend/`：管理后台。运行 `npm ci`、`npm run dev` 或 `npm run build`。
- `new/`：独立 Qt 6 客户端，使用 CMake 或 qmake 构建。运行时用 `PRINTER_API_URL` 配置自建服务的 `/ASA` 地址，`PRINTER_CLIENT_SECRET` 使用该服务的 `SECRET_KEY`，不能使用管理后台密钥。
- `print_dll/`：打印库源代码；需要 Qt 和目标架构的 Zint 库。

仓库不包含旧客户端运行包、生产凭据、本地数据库或业务日志。
