# Mermaid 支持说明

LiteMark 在预览区原生渲染 ```` ```mermaid ```` 代码块。解析、布局与绘制全部由 Qt（QPainter）实现，不依赖 Mermaid.js、浏览器内核或第三方渲染库。

当前实现的是 **Mermaid 常用语法子集**，不是 Mermaid 全量兼容。

## 使用方式

- 代码块语言标记为 `mermaid`（不区分大小写）。
- 编辑区仍按普通代码块显示与高亮；预览区渲染为图表卡片。
- 设置 → 预览 →「显示 Mermaid 图」可关闭预览渲染，关闭后按普通代码块显示（不影响导出）。
- 解析失败、语法不支持或缺少有效数据时，自动降级为普通代码块显示。
- 图表配色跟随预览的深浅色主题，纯静态绘制、无动画，适合墨水屏模式。
- 导出 PDF / DOCX 时，Mermaid 图会渲染为图片嵌入文档。

## 支持的图表类型

| 类型 | 关键字 | 支持内容 |
| --- | --- | --- |
| 流程图 | `flowchart` / `graph` | TD / TB / BT / LR / RL 方向；矩形、圆角、胶囊、圆形、菱形、六边形、子流程、数据库、平行四边形节点；实线、虚线、粗线、带标签边、链式边、`&` 多节点、自环；`subgraph` 分组与 `direction` |
| 时序图 | `sequenceDiagram` | `participant` / `actor` 及 `as` 别名；`->>`、`-->>`、`->`、`-->` 消息与自消息；`Note over/left of/right of`；`loop` / `alt` / `opt` / `par` / `critical` / `break` / `rect` / `box` 块框 |
| 类图 | `classDiagram` / `classDiagram-v2` | `class` 定义、成员属性与方法、`direction`；继承、组合、聚合、关联、依赖关系；类框含标题与成员行 |
| 状态图 | `stateDiagram` / `stateDiagram-v2` | `[*]` 起止点、状态迁移与标签、`state "说明" as ID`、`state X { ... }`、`direction` |
| ER 图 | `erDiagram` | 实体属性块；关系基数连线（`||`、`o{`、`}|` 等）、实线/虚线关系、关系标签 |
| 饼图 | `pie` | `title`、`showData`、`"标签" : 数值`；扇区与图例 |
| 甘特图 | `gantt` | `title`、`dateFormat`、`section`；任务 `id`、`after` 依赖、`d/w/h/m` 时长、`milestone`、`crit`；时间轴、网格、任务条 |
| 思维导图 | `mindmap` | 缩进树、包裹语法（如 `root((LiteMark))`）、节点形状 |
| 时间轴 | `timeline` | `title`、`section`、时期与多事件条目 |
| 用户旅程图 | `journey` / `userJourney` | `title`、`section`、任务、评分与角色 |
| Git 图 | `gitGraph` | `commit`（含 `id:`）、`branch`、`checkout`、`merge` |
| 象限图 | `quadrantChart` | `title`、`x-axis` / `y-axis`、四个象限文案、散点 `名称: [x, y]` |
| 需求图 | `requirementDiagram` / `requirement` | `requirement` / `element` 块及 `id`、`text`、`risk`、`verifymethod`、`type` 字段；关系连线与标签 |
| 桑基图 | `sankey-beta` / `sankey` | CSV 形式的 `来源,目标,数值`；支持引号字段，忽略无效行 |
| 柱线组合图 | `xychart-beta` / `xychart` | `title`、`x-axis` 类别数组、`y-axis` 范围、`bar` 柱状数据、`line` 折线数据 |

## 其他语法说明

- 支持 YAML front matter 与 `%%` 注释行。
- 节点/边标签支持中英文混排；文字尺寸跟随预览字体设置。
- 超宽图表会按版心宽度等比缩放。
- `style`、`classDef`、`class`、`linkStyle`、`click` 等样式/交互语句会被忽略，不改变默认主题配色。

## 已知限制

- 布局采用简化的分层布局，复杂图可能出现边交叉或标签轻微重叠。
- 时序图不区分 `else` 等分支样式，不绘制激活条；类图忽略嵌套类与 `note`；ER 图不绘制左端基数符号；甘特图不计算周末与 `excludes`。
- 不支持 Mermaid 的全部语法与全部图表类型；不在上述表格中的关键字会提示“暂不支持该图表类型”并降级显示。
- 自检用例共 44 条（25 个通过用例、18 个拒绝用例、1 个缩放用例），可用 `LITEMARK_MERMAID_TEST=1` 运行。
