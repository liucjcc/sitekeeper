# AGENTS.md

本文件是工作区的长期规则约定，家里 / 办公室两台电脑共用，随 Git 同步。

## 项目概况

- sitekeeper：C++11 + CMake（≥3.12）工程，入口 src/sitekeeper.cpp
- 通信：内置 libmodbus（third_party/libmodbus；Windows 编静态库，Linux 链系统库）
- 源码模块：src/{alarm,app,api,bus,common,console,control,snap,sys,tag}
- 第三方库：third_party/{cpp-httplib(HTTP/SSE), mathexpr(公式求值), nlohmann(JSON)}
- 配置：config/app_config.json（对外交互）+ config/modbus_config.json（设备侧）
- 构建产物统一输出到 out/（不入库）
- MSVC 编译需 /utf-8（CMakeLists.txt 已配置）；注释与文档使用中文
- 本地调试可用 tools/modbus_sim.cpp（Modbus TCP 从站模拟器）；配套 ConfigTool（WPF）在 tools/ConfigTool

## 工作习惯（用户偏好）

- 使用中文交流，回答简洁，不过多解释
- 默认只输出代码 / 改动，不主动编译、运行或做占用本机资源的验证；明确要求时才执行
- 修改代码遵循现有风格，不做与任务无关的重构
- 涉及以下内容必须先给出方案并经用户确认，再动手：
  - 软件架构设计、业务拆分
  - 功能模块 / 类的设计
  - 文件组织（目录结构、新增文件位置）
- 以最省钱为目标，尽量减少 token 消耗：
  - 只读任务必需的文件片段，不大范围扫描；用 Grep/Glob 精确定位
  - 不重复读取已读取的文件，不重复执行相同查询
  - 不主动生成文档、总结、计划等附加产物
  - 能一步完成的不拆多步，独立操作合并为并行调用
- 长会话控制：对话变长（上下文约 50% 以上）时主动提醒用户执行 /compact 或另开新任务；任务切换前把要点写进 docs/进度.md

## 协作流程

- Git 操作（pull / commit / push）由用户本人执行，助手不操作 Git 仓库（可提醒，但不代执行）
- 收尾时：更新 docs/进度.md（已完成 / 待办 / 关键决策），提交推送由用户完成
- 代码与文档靠 Git 同步；Qoder 记忆跨电脑靠账号云同步（设置 → 记忆 → 记忆共享 → 开启云端同步）

## 技能

- 项目级技能放在 `.qoder/skills/<skill-name>/SKILL.md`，随 Git 共享
