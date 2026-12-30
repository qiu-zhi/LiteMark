# LiteMark Mermaid 渲染示例

本文档用于预览与截图，覆盖 LiteMark 当前支持的 15 类 Mermaid 图表，并附带 ER 图常见画法的专题示例（第 16~18 节）。

## 1. 状态图 stateDiagram-v2

```mermaid
stateDiagram-v2
  direction LR
  [*] --> 未修改
  未修改 --> 已修改 : 编辑
  已修改 --> 已保存 : 保存
  已保存 --> 已修改 : 再次编辑
  已保存 --> [*] : 退出
```

## 2. 流程图 flowchart

```mermaid
flowchart LR
  A([打开文档]) --> B{文件大小}
  B -->|小文件| C[实时预览]
  B -->|大文件| D[(虚拟化排版)]
  C --> E([导出 PDF / DOCX])
  D --> E
```

## 3. 桑基图 sankey-beta

```mermaid
sankey-beta
Markdown,预览,60
Markdown,导出,25
Markdown,设置,15
预览,分栏,35
预览,精简,25
导出,PDF,15
导出,DOCX,10
```

## 4. 饼图 pie

```mermaid
pie title LiteMark 常用视图偏好
  "分栏" : 35
  "编辑" : 30
  "预览" : 25
  "精简" : 10
```

## 5. 类图 classDiagram

```mermaid
classDiagram
  direction LR
  class Document {
    +QString filePath
    +int lineCount
    +setText(text)
    +saveAs(url)
  }
  class EditorState {
    +int cursorLine
    +moveTo(line, offset)
  }
  class PreviewCache {
    +QImage frame(url)
    +clear()
  }
  Document <|-- EditorState : 持有
  Document *-- PreviewCache : 组合
```

## 6. 甘特图 gantt

```mermaid
gantt
  title LiteMark 迭代计划
  dateFormat YYYY-MM-DD
  section 编辑器
    大文件优化 :done, a1, 2024-01-01, 3d
    虚拟化排版 :active, a2, after a1, 4d
  section 导出
    PDF 导出 :crit, a3, after a2, 5d
    正式发布 :milestone, a4, 2024-01-20, 0d
```

## 7. 需求图 requirementDiagram

```mermaid
requirementDiagram
  requirement perf_req {
    id: 1
    text: 1GB 文档快速打开
    risk: 高
    verifymethod: 测试
  }
  requirement export_req {
    id: 2
    text: 支持 PDF 与 DOCX 导出
    risk: 中
    verifymethod: 检查
  }
  element editor {
    type: 应用
  }
  perf_req - satisfies -> editor
  export_req - satisfies -> editor
```

## 8. 柱线组合图 xychart-beta

```mermaid
xychart-beta
  title 大文件打开耗时（秒）
  x-axis [10MB, 100MB, 500MB, 1GB]
  y-axis 耗时 0 --> 6
  bar 柱状 [0.77, 1.09, 3.03, 5.79]
  line 折线 [0.77, 1.09, 3.03, 5.79]
```

## 9. 思维导图 mindmap

```mermaid
mindmap
  root((LiteMark))
    编辑
      源码编辑
      实时预览
    导出
      PDF
      DOCX
    主题
      墨水屏
      自定义背景
```

## 10. 时间轴 timeline

```mermaid
timeline
  title LiteMark 版本路线
  section 2026 Q4
    首个版本 : 编辑器核心 : 分栏预览
    Mermaid 支持 : 15 类图表
  section 2027 Q1
    体验完善 : 应用内更新
```

## 11. 用户旅程图 journey

```mermaid
journey
  title 写一篇技术文章
  section 写作
    整理大纲 : 5 : 作者
    编写正文 : 4 : 作者
  section 发布
    导出 PDF : 5 : 作者
    检查排版 : 3 : 作者
```

## 12. 象限图 quadrantChart

```mermaid
quadrantChart
  title 功能优先级
  x-axis 成本低 --> 成本高
  y-axis 价值低 --> 价值高
  quadrant-1 重点投入
  quadrant-2 快速实现
  quadrant-3 暂缓
  quadrant-4 谨慎评估
  Mermaid图表: [0.7, 0.68]
  多语言界面: [0.72, 0.28]
  目录大纲: [0.3, 0.62]
  高级模板: [0.28, 0.3]
```

## 13. ER 图 erDiagram

```mermaid
erDiagram
  DOCUMENT ||--o{ TAB : contains
  TAB ||--|| EDITOR_STATE : tracks
  DOCUMENT {
    string filePath
    int lineCount
  }
  TAB {
    string title
    bool modified
  }
  EDITOR_STATE {
    int cursorLine
    int cursorOffset
  }
```

## 14. 时序图 sequenceDiagram

```mermaid
sequenceDiagram
  participant U as 用户
  participant E as 编辑器
  participant P as 预览区
  U->>E: 打开文档
  E->>P: 排版可见行
  P-->>U: 显示预览
  U->>E: 编辑内容
  E->>P: 增量重排
  P-->>U: 实时刷新
  Note over U,P: 编辑与预览按行对齐
```

## 15. Git 图 gitGraph

```mermaid
gitGraph
  commit id: "init"
  branch mermaid
  commit id: "parser"
  commit id: "layout"
  checkout main
  commit id: "menus"
  merge mermaid
```

## 16. ER 图画法一：Crow's Foot（乌鸦脚 / IE 表示法）

Mermaid 原生 `erDiagram` 默认使用 Crow's Foot（乌鸦脚）表示法。在实体框边由近到远依次为「多/单本体 + 零/一修饰符」：
- 竖线 `|` 表示一，空心圆 `o` 表示零，三叉开口朝框的乌鸦脚 `{` 表示多。
- `||` 恰好一；`|o` 或 `o|` 零或一；`|{` 或 `}|` 一或多；`o{` 或 `}o` 零或多（左右写法镜像对称）。
- `--` 实线表示标识关系（子实体依赖父实体存在），`..` 虚线表示非标识关系。

### 16.1 八种左右基数组合（竖向）

```mermaid
erDiagram
  A ||--o{ B : 恰好一 对 零或多
  C |o--o| D : 零或一 对 零或一
  E }|--|{ F : 一或多 对 一或多
  G }o--o{ H : 零或多 对 零或多
  I ||--|| J : 一对一
```

### 16.2 横向布局 + 实线/虚线与属性块

```mermaid
erDiagram
  direction LR
  CUSTOMER ||--o{ ORDER : 下单
  ORDER ||--|{ LINE_ITEM : 包含
  PRODUCT |o--o{ REVIEW : 被评价
  ORDER }|..o| DISCOUNT : 使用优惠
  CUSTOMER {
    string customer_id PK
    string name
  }
  ORDER {
    string order_id PK
    date created_at
  }
```

## 17. ER 图画法二：关联基数标注法（`1`、`N`、`0..N`、`(0,1)`）

在 UML 类图或简化数据建模中，常在连线两端直接写数字或区间基数。可用 Mermaid 的 `flowchart`（或 `classDiagram`）配合标签表达：

### 17.1 数字/区间标签（flowchart 方式，无箭头连线）

```mermaid
flowchart LR
  C["客户 Customer"] ---|"1"| PL{"下单 places"}
  PL ---|"0..N"| O["订单 Order"]
  O ---|"1"| LI{"包含 contains"}
  LI ---|"1..N"| P["商品 Product"]
```

### 17.2 (min, max) 基数区间标注

```mermaid
flowchart TD
  S["学生 Student"] ---|"(0, N)"| EN{"选课 enrolls"}
  EN ---|"(1, N)"| K["课程 Course"]
  T["教师 Teacher"] ---|"(1, 1)"| TE{"授课 teaches"}
  TE ---|"(1, N)"| K
```

## 18. ER 图画法三：Chen 表示法（实体-关系经典教材画法）

Peter Chen 1976 年提出的经典画法：**矩形表示实体、菱形表示关系、椭圆表示属性、连线旁标注 `1` / `N` / `M`**。用 `flowchart` 的矩形 `[ ]`、菱形 `{ }`、椭圆 `([ ])` 与无箭头连线即可完整绘制：

### 18.1 经典 1:N 与 M:N 关系（含属性椭圆）

```mermaid
flowchart LR
  STU["学生 Student"] --- cid(["学号"])
  STU --- sname(["姓名"])
  STU ---|"1"| R1{"选修 enrolls"}
  R1 ---|"M"| CRS["课程 Course"]
  CRS --- cname(["课程名"])
  CRS ---|"1"| R2{"主讲 teaches"}
  R2 ---|"N"| T["教师 Teacher"]
```

### 18.2 紧凑 Chen 示意（聚焦实体与联系）

```mermaid
flowchart LR
  A["部门 Dept"] ---|"1"| W{"雇佣 works_in"} ---|"N"| B["员工 Emp"]
  B ---|"M"| P{"参与 works_on"} ---|"N"| C["项目 Project"]
```
