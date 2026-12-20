import asyncio
import logging
from datetime import datetime, timedelta
from zoneinfo import ZoneInfo

from contextlib import asynccontextmanager
from fastapi import FastAPI

from .config import get_settings
from .database import Base, engine
from .debug_log import ASADebugMiddleware, setup_asa_debug_logger
from .routers import admin, asa

log = logging.getLogger("main")


async def _daily_lottery_fetch():
    """每天指定时刻 (默认 23:00 北京时间) 拉取一次福彩 3D 开奖号。"""
    from .lottery_fetch import daily_fetch_and_apply

    settings = get_settings()
    tz = ZoneInfo(settings.lottery_fetch_timezone)

    while True:
        now = datetime.now(tz)
        next_run = now.replace(
            hour=settings.lottery_fetch_hour,
            minute=settings.lottery_fetch_minute,
            second=0,
            microsecond=0,
        )
        if now >= next_run:
            next_run += timedelta(days=1)

        wait_seconds = (next_run - now).total_seconds()
        log.info(
            "next lottery fetch scheduled at %s (%s)",
            next_run.strftime("%Y-%m-%d %H:%M:%S"),
            settings.lottery_fetch_timezone,
        )
        await asyncio.sleep(wait_seconds)

        try:
            result = await daily_fetch_and_apply()
            log.info("daily lottery fetch result: %s", result.get("message"))
        except Exception as exc:
            log.warning("daily lottery fetch error: %s", exc)


@asynccontextmanager
async def lifespan(app: FastAPI):
    task = asyncio.create_task(_daily_lottery_fetch())
    yield
    task.cancel()


def create_app() -> FastAPI:
    settings = get_settings()

    logging.basicConfig(
        level=logging.INFO,
        format="%(asctime)s [%(levelname)s] %(name)s: %(message)s",
    )
    setup_asa_debug_logger()

    app = FastAPI(
        lifespan=lifespan,
        title="Printer mock backend",
        version="0.2.0",
        description=(
            "本地模拟 AA.exe (Chuanqi v1.0.6.6) 调用的 /ASA/*.php 后端服务。"
            " /ASA/huoqulishiliebiao.php 已按真实抓包响应 1:1 对齐, 其它接口仍为 stub。"
        ),
    )

    app.add_middleware(ASADebugMiddleware)

    Base.metadata.create_all(bind=engine)

    app.include_router(asa.router)
    app.include_router(admin.router)

    @app.get("/", include_in_schema=False)
    def root():
        return {
            "service": "printer-mock-backend",
            "docs": "/docs",
        }

    return app


app = create_app()


if __name__ == "__main__":
    import uvicorn
    s = get_settings()
    uvicorn.run("app.main:app", host=s.app_host, port=s.app_port, reload=True)
