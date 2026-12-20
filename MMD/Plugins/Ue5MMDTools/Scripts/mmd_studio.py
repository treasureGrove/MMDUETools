#!/usr/bin/env python3
"""当前 UE 编辑器会话的命令行与 MCP 标准输入输出入口。"""
import argparse
import base64
import math
import json
import os
from pathlib import Path
import sys
import time
import uuid


# 两个入口共用命令、参数和说明。未暴露任意执行脚本的命令。
COMMANDS = {
    'asset.search': ('在已挂载的资产目录搜索名称和类型，目录默认 /Game，class_name 如 AnimSequence', 'folder filter class_name'),
    'scene.inspect': ('查看关卡对象与完整路径，可按名称或选中状态筛选', 'filter selected'),
    'scene.studio': ('一键试拍。保留已有材质覆盖与调色，复用棚拍灯、背景及全身相机。无切镜时绑定当前主序列，可一步撤销', 'actor camera reuse'),
    'actor.spawn': ('放置角色蓝图、网格或舞台预设', 'asset! location'),
    'actor.select': ('选中关卡对象', 'actor!'),
    'actor.transform': ('修改世界坐标或旋转', 'actor location rotation'),
    'light.rig': ('创建或调整三点灯组。studio 附无缝背景，用 reuse 指定三盏灯或用 reuse_level 复用当前层级唯一工作台灯组', 'actor preset location reuse reuse_level'),
    'look.status': ('查看当前层级的工作台调色与光照设置', ''),
    'look.apply': ('独立修改调色、强度或全局光照。只更新工作台体积，保留关卡原有后处理', 'preset strength quality'),
    'look.reset': ('停用当前层级的工作台调色与光照覆盖', ''),
    'light.set': ('修改灯光强度、色温（1700 到 12000 K）或变换', 'actor intensity temperature location rotation'),
    'camera.frame': ('给角色取景，shot 可用 full 或 portrait。camera 指定已有工作台电影机，reuse_level 复用当前层级唯一工作台相机，keep_selection 保留原选择', 'actor shot camera keep_selection reuse_level'),
    'camera.set': ('调整电影机焦距 lens 毫米、光圈 aperture 或手动对焦距离 focus 厘米', 'actor lens aperture focus'),
    'viewport.look': ('将未锁定的透视视口对齐到相机，game 控制游戏视图', 'actor game'),
    'viewport.capture': ('保存关卡透视视口 PNG 并返回本机路径', ''),
    'sequence.create': ('新建可编辑的关卡序列', ''),
    'sequence.seek': ('按显示帧号定位已暂停的当前主序列', 'frame!'),
    'sequence.open': ('打开指定关卡序列', 'asset!'),
    'motion.apply': ('追加角色的 AnimSequence 动作', 'actor asset! sequence'),
    'sequence.camera': ('向序列绑定指定关卡摄像机', 'actor sequence'),
    'sequence.audio': ('向序列添加 SoundBase 资产', 'asset! sequence'),
    'render.queue': ('将已保存的关卡和序列加入 Movie Render Queue，不启动渲染', 'sequence preset'),
    'material.list': ('查看角色材质槽', 'actor'),
    'material.style': ('按部位给整位角色换风格，保留底图并随关卡保存。original 恢复换风格前的绑定', 'actor preset!'),
    'material.outline': ('调整角色风格已接管的 PMX 描边，保留局部手调材质', 'actor preset!'),
    'material.promote': ('将工作台风格内嵌实例另存为独立材质并绑定', 'actor slot!'),
    'material.parameters': ('列出材质槽可调整的标量和颜色', 'actor slot!'),
    'material.tune': ('保存独立实例并绑定到指定槽，value 为标量或线性 RGBA 数组', 'actor slot! parameter! value!'),
    'material.apply': ('应用材质，mode 为 parent 时保留贴图生成新实例，direct 直接替换', 'actor slot! material! mode same_role source_base_parameter base_parameter'),
    'material.reset': ('将指定槽恢复为网格默认材质', 'actor slot! same_role'),
    'material.restore': ('从角色预设快照恢复整位角色的原材质、阴影与描边，换网格后仅清理旧预设', 'actor'),
    'material.library': ('查看材质库，可筛选父材质', 'parents_only'),
    'material.register': ('注册已挂载的材质目录', 'folder!'),
    'material.unregister': ('取消目录注册，保留资产', 'folder!'),
    'material.parent.create': ('复制表面父材质，保留共享贴图和函数', 'material! name!'),
    'material.pack.save': ('从目录或材质完整路径数组创建材质包', 'name! folders materials'),
    'material.pack.load': ('选择材质包，空字符串回到目录库', 'pack!'),
    'physics.inspect': ('读取角色物理配置与指定下标的刚体、关节数据', 'actor index'),
    'physics.configure': ('配置角色物理，mode 可用 always、playback 或 off', 'actor mode floor gravity show_bodies show_joints'),
    'physics.reset': ('重新初始化角色物理', 'actor'),
    'physics.body': ('调整指定刚体', 'actor index! mass group mask type friction restitution linear_damping angular_damping position rotation size revert'),
    'physics.joint': ('调整指定关节', 'actor index! position rotation spring_position spring_rotation limit_min limit_max position_min position_max revert'),
    'physics.bake': ('使用指定动画烘焙物理到新动画资产', 'actor asset! fps warmup'),
    'physics.restore': ('恢复角色物理设置', 'actor'),
}


def live(pid):
    if os.name != 'nt':
        os.kill(pid, 0)
        return True
    import ctypes
    kernel = ctypes.WinDLL('kernel32')
    kernel.OpenProcess.restype = ctypes.c_void_p
    handle = kernel.OpenProcess(0x100000, False, pid)
    if not handle:
        return False
    try:
        return kernel.WaitForSingleObject(ctypes.c_void_p(handle), 0) == 258
    finally:
        kernel.CloseHandle(ctypes.c_void_p(handle))


def active_session(project, pid):
    root = project.resolve()
    if root.suffix == '.uproject':
        if not root.is_file():
            raise ValueError('找不到工程文件')
        root = root.parent
    sessions = []
    for active in (root / 'Saved/MMDStudio/Live').glob('*/active.json'):
        try:
            info = json.loads(active.read_text(encoding='utf-8-sig'))
            owner = int(info['pid'])
            if owner <= 0 or (pid is not None and owner != pid):
                continue
            if project.suffix == '.uproject' and info['project'].lower() != project.name.lower():
                continue
            if live(owner):
                sessions.append((owner, active.parent))
        except (KeyError, TypeError, OSError, ValueError):
            continue
    if not sessions:
        raise ValueError('请在指定工程的 MMD Studio 工作台开启本机 CLI / MCP 编辑。')
    if len(sessions) != 1:
        raise ValueError('检测到多个会话，请指定 --pid。当前 PID 为 ' + str([s[0] for s in sessions]))
    return sessions[0][1]


def invoke(options, action, args):
    if action not in COMMANDS or not isinstance(args, dict):
        raise ValueError('需要已注册命令和 JSON 对象参数')
    validate(action, args)
    if not 1 <= options.timeout <= 86400:
        raise ValueError('超时时间应在 1 至 86400 秒之间')
    session = active_session(options.project, options.pid)
    key = uuid.uuid4().hex
    deadline = time.monotonic() + options.timeout
    payload = json.dumps(dict(action=action, args=args, deadline=int(time.time()) + options.timeout + 1),
                         allow_nan=False, ensure_ascii=False).encode('utf-8')
    if len(payload) > 65536:
        raise ValueError('请求不能超过 64 KiB')
    temp = session / (key + '.tmp')
    pending = session / (key + '.request')
    result = session / (key + '.json')
    try:
        temp.write_bytes(payload)
        temp.replace(pending)
        while time.monotonic() < deadline:
            if result.exists():
                return json.loads(result.read_text(encoding='utf-8-sig'))
            if not (session / 'active.json').is_file():
                raise ValueError('会话已关闭，请检查关卡变更后再试。')
            time.sleep(.05)
        raise ValueError('等待编辑器超时。已开始的操作可能仍在执行，请先检查场景。')
    finally:
        for path in (temp, pending, result):
            path.unlink(missing_ok=True)


def schema(action):
    fields = COMMANDS[action][1]
    props = {}
    required = []
    for key in fields.split():
        name = key.rstrip('!')
        if key != name:
            required.append(name)
        if name in ('rotation', 'location', 'position', 'size', 'spring_rotation', 'spring_position',
                    'limit_min', 'limit_max', 'position_min', 'position_max'):
            spec = dict(type='array', items={'type': 'number'}, minItems=3, maxItems=3)
            if action.startswith('physics.'):
                spec['description'] = 'PMX 原始三元数据，角度为弧度'
            else:
                spec['description'] = '[X,Y,Z] 厘米' if name == 'location' else '[Pitch,Yaw,Roll] 度'
        elif name == 'value':
            spec = dict(oneOf=[dict(type='number', minimum=-10000, maximum=10000),
                               dict(type='array', items=dict(type='number', minimum=0, maximum=16),
                                    minItems=4, maxItems=4)])
        elif name == 'strength' and action == 'look.apply':
            spec = dict(type='number', minimum=0, maximum=1)
        elif name == 'frame':
            spec = dict(type='integer', minimum=-100000000, maximum=100000000)
        elif name in ('lens', 'aperture', 'focus'):
            spec = dict(type='number', minimum=0.1, maximum=1e8)
        elif name == 'reuse':
            spec = dict(type='array', items={'type': 'string'}, minItems=3, maxItems=3,
                        description='上次 light.rig 返回的 lights 数组中三个 actor 路径，依次为主灯、补光、轮廓光')
        elif name in ('folders', 'materials'):
            spec = dict(type='array', items={'type': 'string'})
        elif name in ('intensity', 'temperature', 'gravity', 'mass', 'friction', 'restitution',
                      'linear_damping', 'angular_damping'):
            spec = dict(type='number', minimum=1700 if name == 'temperature' else 0,
                        maximum={'intensity': 1e9, 'temperature': 12000, 'gravity': 100, 'mass': 10000,
                                 'friction': 10}.get(name, 1))
        elif name in ('slot', 'index', 'group', 'mask', 'type', 'fps', 'warmup'):
            spec = dict(type='integer', minimum=0, maximum={'group': 15, 'mask': 65535, 'type': 2,
                                                           'warmup': 600}.get(name, 2147483647))
            if name == 'fps':
                spec['enum'] = [30, 60]
        elif name in ('selected', 'game', 'keep_selection', 'reuse_level', 'parents_only', 'floor', 'show_bodies', 'show_joints', 'same_role', 'revert'):
            spec = dict(type='boolean')
        else:
            spec = dict(type='string')
        if name == 'actor':
            spec['description'] = 'scene.inspect 返回的完整对象路径。可省略时使用唯一选中对象。'
        if name == 'camera':
            spec['description'] = '上次 camera.frame 返回的工作台相机 actor 完整路径'
        if name in ('asset', 'material', 'sequence'):
            spec['description'] = '完整 UE 资产路径，例如 /Game/Mesh.Hero'
        if name == 'mode':
            spec['enum'] = ['always', 'playback', 'off'] if action == 'physics.configure' else ['parent', 'direct']
        if name == 'shot':
            spec['enum'] = ['full', 'portrait']
        if action == 'light.rig' and name == 'preset':
            spec['enum'] = ['studio', 'portrait', 'sunset']
        if action == 'look.apply' and name == 'preset':
            spec['enum'] = ['none', 'daylight', 'sakura', 'sunset', 'neon', 'ink']
        if action == 'look.apply' and name == 'quality':
            spec['enum'] = ['level', 'draft', 'lumen', 'cinematic']
        if action == 'material.style' and name == 'preset':
            spec['enum'] = ['cel', 'pastel', 'nocturne', 'original']
        if action == 'material.outline' and name == 'preset':
            spec['enum'] = ['source', 'soft', 'ink', 'off']
        props[name] = spec
    return dict(type='object', properties=props, required=required, additionalProperties=False)


def validate(action, args):
    contract = schema(action)
    if action == 'look.apply' and (not args or (args.get('preset') == 'none' and 'strength' in args)):
        raise ValueError('请指定调色预设、光照档位或强度。停用调色时请省略强度。')
    fields = contract['properties']
    extra = args.keys() - fields.keys()
    missing = set(contract['required']) - args.keys()
    if extra or missing:
        raise ValueError(f'未知参数 {sorted(extra)}，缺少参数 {sorted(missing)}')

    def matches(rule, value):
        if 'oneOf' in rule:
            return any(matches(option, value) for option in rule['oneOf'])
        kind = rule['type']
        if kind == 'array':
            return (isinstance(value, list) and rule.get('minItems', 0) <= len(value) <= rule.get('maxItems', 65536)
                    and all(matches(rule['items'], item) for item in value))
        if kind == 'boolean':
            return isinstance(value, bool)
        if kind == 'string':
            return isinstance(value, str) and '\0' not in value
        if type(value) not in (int, float) or (kind == 'integer' and type(value) is not int):
            return False
        return rule.get('minimum', -1e8) <= value <= rule.get('maximum', 1e8) and math.isfinite(value)

    for key, value in args.items():
        rule = fields[key]
        if not matches(rule, value) or ('enum' in rule and value not in rule['enum']):
            raise ValueError(f'{key} 参数类型或范围错误')


def tool_name(action):
    return 'mmd_' + action.replace('.', '_')


def dispatch(options, method, params):
    if method == 'initialize':
        supported = ('2024-11-05', '2025-03-26', '2025-06-18', '2025-11-25')
        requested = params.get('protocolVersion')
        return dict(protocolVersion=requested if requested in supported else supported[-1],
                    capabilities={'tools': {}}, serverInfo={'name': 'ue5-mmd-studio', 'version': '1.0'})
    if method == 'ping':
        return {}
    if method == 'tools/list':
        return {'tools': [dict(name=tool_name(a), description=d, inputSchema=schema(a))
                          for a, (d, _) in COMMANDS.items()]}
    if method == 'tools/call':
        names = {tool_name(a): a for a in COMMANDS}
        name = params.get('name')
        if name not in names:
            raise ValueError('未注册的工具')
        try:
            reply = invoke(options, names[name], params.get('arguments', {}))
        except (ValueError, OSError) as exc:
            reply = {'ok': False, 'error': str(exc)}
        content = [{'type': 'text', 'text': json.dumps(reply, ensure_ascii=False)}]
        if reply.get('ok') and names[name] == 'viewport.capture':
            root = options.project.resolve()
            frames = ((root.parent if root.suffix == '.uproject' else root) / 'Saved/MMDStudio/Frames').resolve()
            try:
                path = Path(reply['result']['image']).resolve()
                if path.parent == frames and path.suffix == '.png' and path.stat().st_size <= 8 * 1024 * 1024:
                    content.append(dict(type='image', mimeType='image/png',
                                        data=base64.b64encode(path.read_bytes()).decode('ascii')))
            except (OSError, KeyError, ValueError):
                pass
        return {'content': content, 'isError': not reply.get('ok')}
    raise LookupError('未知方法')


def serve(options):
    for line in sys.stdin:
        response = {'jsonrpc': '2.0', 'id': None}
        try:
            msg = json.loads(line)
            if not isinstance(msg, dict) or msg.get('jsonrpc') != '2.0' or not isinstance(msg.get('method'), str):
                response['error'] = {'code': -32600, 'message': 'Invalid Request'}
            elif 'id' not in msg:
                continue
            else:
                response['id'] = msg['id']
                params = msg.get('params', {})
                if not isinstance(params, dict):
                    raise ValueError('需要对象参数')
                response['result'] = dispatch(options, msg['method'], params)
        except json.JSONDecodeError:
            response['error'] = {'code': -32700, 'message': 'Parse error'}
        except (ValueError, TypeError) as exc:
            response['error'] = {'code': -32602, 'message': str(exc)}
        except LookupError as exc:
            response['error'] = {'code': -32601, 'message': str(exc)}
        print(json.dumps(response, ensure_ascii=False), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['help', 'mcp', *COMMANDS])
    parser.add_argument('args', nargs='?', default='{}', help='JSON 对象，也可用 - 从标准输入读取')
    parser.add_argument('--project', type=Path, default=Path.cwd())
    parser.add_argument('--pid', type=int)
    parser.add_argument('--timeout', type=int, default=60)
    options = parser.parse_args()
    if options.action == 'mcp':
        serve(options)
        return 0
    if options.action == 'help':
        print(json.dumps(COMMANDS, ensure_ascii=False, indent=2))
        return 0
    try:
        args = json.loads(sys.stdin.read() if options.args == '-' else options.args)
        reply = invoke(options, options.action, args)
    except (OSError, ValueError) as exc:
        reply = {'ok': False, 'error': str(exc)}
    print(json.dumps(reply, ensure_ascii=False))
    return 0 if reply.get('ok') else 1


if __name__ == '__main__':
    for stream in (sys.stdin, sys.stdout):
        stream.reconfigure(encoding='utf-8')
    sys.exit(main())
