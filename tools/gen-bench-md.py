#!/usr/bin/env python3
"""生成指定体积的 Markdown 测试文件（性能测试用）。

用法：
    python tools/gen-bench-md.py <输出目录> <10M|100M|500M|1G> [更多尺寸...]

内容按技术文档的常见构成混合：多级标题 / 段落 / 有序与无序列表 / 代码块 /
表格 / 引用块 / 分隔线，正文里带行内强调、链接、行内代码。UTF-8 + LF。

为什么要"混合"而不是重复同一段：纯重复的大文件在页缓存里几乎是理想状态，
测出来的解析速度会偏乐观；真实的文档块类型是交替的，行长也不齐。

生成是流式的：先拼好 4MB 的块再反复写出，1GB 的文件十几秒就完事，
不会在内存里攒出 1GB 的字符串。
"""

import os
import random
import sys

SIZES = {
    "10M": 10 * 1024 ** 2,
    "100M": 100 * 1024 ** 2,
    "500M": 500 * 1024 ** 2,
    "1G": 1024 ** 3,
}

# 段落模板：{n} 会被换成序号，避免整篇一模一样
PARAS = [
    "在把这一段路走通之前，我们先确认了几件事：数据的来源、刷新的时机，"
    "以及失败的时候该往哪一层回退。**结论**是：先做最笨的那版，把边界条件列全，"
    "再谈优化。",
    "这里有个容易忽略的细节：`{n}` 号接口在超时之后并不会立刻失败，"
    "而是先重试两次才返回错误码。调用方如果只判 `!= 0`，日志里就会看到一堆"
    "莫名其妙的空指针。参见 [设计文档](https://example.com/design/{n})。",
    "上一版的问题在于把*判断*和*执行*混在了一起。判断是纯函数，跑一百遍结果都一样；"
    "执行要碰外部状态，重试的代价也不一样。拆开之后，测试就能只测判断那一半。",
    "性能上，这一段的耗时从 `{n}` 毫秒降到了十几毫秒，主要不是靠改算法，"
    "而是少了几次不必要的全量拷贝。**拷贝比计算贵**，这句话在数据量大的时候尤其明显。",
    "有些同事担心这样改会破坏兼容性。实测下来，老数据走的是同一条路径，"
    "只是多走了一层判断；新数据才会走优化分支。灰度期间观察了 `{n}` 天，"
    "没有出现异常。",
    "如果一定要挑一个最关键的因素，那就是**先测量再动手**。"
    "没有数据的时候，我们凭直觉改了三个地方，只有一个是真的瓶颈 —— "
    "另外两个纯属白费工。",
    "边界情况列了十几条，最容易被忘掉的是空文件和只有一个字符的文件。"
    "解析器在这两种情况下都会走出不同的分支，而线上恰好出现过一次空文件。",
    "这里的取舍是：宁可多花一点时间做一次完整校验，也不要在下游埋一个"
    "难以复现的坑。**校验失败要能说清楚是哪一步失败**，这是基本的可观测性要求。",
]

BULLETS = [
    "先把输入输出定下来，中间过程随便改",
    "错误要能定位到具体是哪一步",
    "超过阈值的部分降级，不要整体失败",
    "日志里带一个能串起全链路的 id",
    "压测脚本和数据生成脚本放在一起",
]

CODE = """```cpp
// {n}: 一次完整的小流程
int run(const Context &ctx) {
    if (!ctx.ready())
        return kNotReady;
    auto items = load(ctx.batch);
    auto result = transform(items);
    if (!result.ok()) {
        report(ctx.id, result.error());
        return kFailed;
    }
    persist(result);
    return kOk;
}
```"""


def build_chunk(rng, start_index, target_bytes):
    """拼一块内容（字节数 >= target_bytes）。"""
    out = []
    size = 0
    i = start_index
    while size < target_bytes:
        kind = rng.random()
        n = i
        if kind < 0.12:
            block = "\n## {n}. {title}\n\n".format(n=n, title=rng.choice([
                "整体结构", "关键路径", "失败处理", "度量口径", "灰度策略",
                "回滚方案", "容量估算", "依赖关系"]))
        elif kind < 0.20:
            block = "\n### {n}. 小节\n\n".format(n=n)
        elif kind < 0.52:
            block = "\n" + rng.choice(PARAS).format(n=n) + "\n"
        elif kind < 0.68:
            items = rng.sample(BULLETS, rng.randint(3, 5))
            block = "\n" + "".join("- {0}\n".format(x) for x in items)
        elif kind < 0.76:
            items = rng.sample(BULLETS, rng.randint(2, 4))
            block = "\n" + "".join("{0}. {1}\n".format(k + 1, x) for k, x in enumerate(items))
        elif kind < 0.84:
            # CODE 里有 C++ 的大括号，不能用 str.format（会被当成占位符报错）
            block = "\n" + CODE.replace("{n}", str(n)) + "\n"
        elif kind < 0.90:
            rows = ["| 指标 | 数值 | 说明 |", "| --- | --- | --- |"]
            for _ in range(rng.randint(2, 5)):
                rows.append("| {0} | {1} | {2} |".format(
                    rng.choice(["P50", "P95", "P99", "QPS", "错误率", "内存"]),
                    rng.choice(["12 ms", "340 ms", "1.2 %", "820", "256 MB"]),
                    rng.choice(["正常", "偶发抖动", "需要关注"])))
            block = "\n" + "\n".join(rows) + "\n"
        elif kind < 0.95:
            block = "\n> {0}\n".format(rng.choice([
                "这一步的取舍写在设计文档里，别在代码里猜。",
                "所有指标都要能按时间窗聚合，否则没法看趋势。",
                "回滚路径必须演练过，没演练过的回滚方案等于没有。",
            ]))
        else:
            block = "\n---\n"

        out.append(block)
        size += len(block.encode("utf-8"))
        i += 1
    return "".join(out), i


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    outdir = sys.argv[1]
    os.makedirs(outdir, exist_ok=True)
    rng = random.Random(20261129)

    for spec in sys.argv[2:]:
        if spec not in SIZES:
            print("unknown size: {0}".format(spec))
            return 2
        target = SIZES[spec]
        path = os.path.join(outdir, "bench-{0}.md".format(spec))
        chunk_bytes = 4 * 1024 * 1024
        written = 0
        index = 0
        with open(path, "wb") as f:
            while written < target:
                chunk, index = build_chunk(rng, index, chunk_bytes)
                data = chunk.encode("utf-8")
                # 最后一块裁到目标大小
                if written + len(data) > target:
                    data = data[:target - written]
                f.write(data)
                written += len(data)
        print("{0}: {1} bytes ({2:.1f} MiB) -> {3}".format(
            spec, written, written / 1024.0 / 1024.0, path))
    return 0


if __name__ == "__main__":
    sys.exit(main())
