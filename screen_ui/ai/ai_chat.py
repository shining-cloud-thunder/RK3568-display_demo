#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""大肥鱼-ai 请求脚本。

C 侧把 {"messages":[{"role":..,"content":..}, ...]} 写到临时文件，
本脚本补上 system prompt 后请求 DeepSeek，把回复以纯文本写到 stdout。
"""

import json
import sys
import urllib.error
import urllib.request

API_URL = "https://api.deepseek.com/v1/chat/completions"
API_KEY = "sk-4f3fc6d91ccc4952a9d4b9578193d682"
MODEL = "deepseek-flash"
TEMPERATURE = 0.8
MAX_TOKENS = 600
SYSTEM_PROMPT = "你在rk3568的开发板上，能少说话就少说话，我要节约我的tokens"


def fail(msg):
    sys.stdout.write(msg)
    return 0


def main():
    if len(sys.argv) < 2:
        return fail("参数错误")

    try:
        with open(sys.argv[1], "r", encoding="utf-8") as fp:
            req = json.load(fp)
    except Exception:
        return fail("请求数据损坏")

    messages = [{"role": "system", "content": SYSTEM_PROMPT}]
    for item in req.get("messages", []):
        role = item.get("role")
        content = (item.get("content") or "").strip()
        if role in ("user", "assistant") and content:
            messages.append({"role": role, "content": content})

    body = json.dumps({
        "model": MODEL,
        "messages": messages,
        "temperature": TEMPERATURE,
        "max_tokens": MAX_TOKENS,
        "stream": False,
    }).encode("utf-8")

    request = urllib.request.Request(API_URL, data=body, headers={
        "Content-Type": "application/json",
        "Authorization": "Bearer " + API_KEY,
    })

    try:
        with urllib.request.urlopen(request, timeout=60) as resp:
            data = json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as e:
        return fail("请求失败(%d)" % e.code)
    except Exception:
        return fail("网络异常")

    try:
        message = data["choices"][0]["message"]
    except (KeyError, IndexError, TypeError):
        return fail("回复格式异常")

    # deepseek-flash 有时把内容放在 reasoning_content 里，content 为空
    text = (message.get("content") or "").strip()
    if not text:
        text = (message.get("reasoning_content") or "").strip()
    if not text:
        text = "（没有内容）"

    sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
