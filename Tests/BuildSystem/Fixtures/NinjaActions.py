"""从 Ninja 日志读取编译、链接与归档的最后一次动作。"""


def engine_actions(log, suffixes=(b".obj", b".dll", b".lib", b".exe")):
    # Ninja 会重整历史记录；每一编译、链接输出最后一次实际动作应当保持一致。
    actions = {}
    for line in log.splitlines():
        fields = line.split(b"\t")
        if len(fields) == 5 and fields[3].lower().endswith(suffixes):
            actions[fields[3]] = fields[:3] + fields[4:]
    if not actions:
        raise AssertionError("No comparable Engine compile or link actions")
    return actions
