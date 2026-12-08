@echo off
cd /d D:\sitekeeper

:: 加载 fnm 环境（cmd 写法）
FOR /f "tokens=*" %%z IN ('fnm env --use-on-cd') DO CALL %%z

:: 切换 Node 版本
fnm use 26.14.0

:: 确认版本
node -v

:: 启动（用 npx.cmd 避开 ps1 限制）
call npx.cmd @deepseek-ai/dsh@alpha web

pause