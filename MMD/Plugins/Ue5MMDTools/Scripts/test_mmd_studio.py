"""在 Scripts 目录执行 python -B -m unittest test_mmd_studio。"""
import io
import json
import os
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import mmd_studio as studio


class StudioTests(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        project = self.root / 'Demo.uproject'
        project.touch()
        self.options = SimpleNamespace(project=project, pid=None, timeout=1)

    def session(self, name='A', pid=None):
        directory = self.root / 'Saved/MMDStudio/Live' / name
        directory.mkdir(parents=True)
        info = {'pid': pid or os.getpid(), 'project': self.options.project.name}
        (directory / 'active.json').write_text(json.dumps(info), encoding='utf-8')
        return directory

    def test_select_editor(self):
        with self.assertRaises(ValueError):
            studio.active_session(self.root, None)
        target = self.session()
        self.assertEqual(studio.active_session(self.options.project, None), target)
        self.session('B', os.getpid() + 1)
        with patch.object(studio, 'live', return_value=True):
            with self.assertRaisesRegex(ValueError, '--pid'):
                studio.active_session(self.root, None)
            self.assertEqual(studio.active_session(self.root, os.getpid()), target)

    def test_parameter_types(self):
        studio.validate('light.rig', {'preset': 'studio'})
        studio.validate('look.status', {})
        studio.validate('look.apply', {'preset': 'neon', 'quality': 'lumen', 'strength': .65})
        studio.validate('look.apply', {'quality': 'draft'})
        studio.validate('look.reset', {})
        studio.validate('material.style', {'preset': 'cel'})
        studio.validate('scene.studio', {})
        studio.validate('light.rig', {'preset': 'studio', 'reuse_level': True})
        studio.validate('camera.frame', {'reuse_level': True})
        studio.validate('material.outline', {'preset': 'off'})
        studio.validate('material.promote', {'slot': 0})
        studio.validate('light.rig', {'reuse': ['key', 'fill', 'rim'], 'preset': 'sunset'})
        studio.validate('camera.frame', {'camera': 'cine', 'keep_selection': False})
        studio.validate('physics.joint', {'index': 3, 'spring_rotation': [1, 1, 2]})
        studio.validate('material.pack.save', {'name': '衣服', 'folders': ['/Game/Looks']})
        studio.validate('material.tune', {'slot': 1, 'parameter': 'Tint', 'value': [1, 1, .3, 1]})
        studio.validate('material.restore', {})
        for action, args in [('light.set', {'temperature': 1}), ('scene.inspect', {'selected': 0}),
                             ('look.apply', {}), ('look.apply', {'quality': 'ultra'}),
                             ('look.apply', {'strength': 2}), ('look.apply', {'strength': True}),
                             ('look.apply', {'preset': 'none', 'strength': .2}),
                             ('look.reset', {'preset': 'ink'}), ('material.style', {'preset': 'bad'}),
                             ('material.promote', {}), ('material.style', {}),
                             ('material.outline', {'preset': 'cel'}),
                             ('scene.studio', {'reuse': []}), ('light.rig', {'reuse_level': 'true'}),
                             ('material.restore', {'slot': 0}),
                             ('light.rig', {'reuse': ['key']}), ('camera.frame', {'keep_selection': 1}),
                             ('material.apply', {'slot': 1}), ('physics.body', {'index': True}),
                             ('physics.bake', {'asset': 'bad', 'fps': 48}), ('scene.inspect', {'extra': 1}),
                             ('actor.transform', {'location': [1, 2]}), ('light.set', {'intensity': float('nan')})]:
            with self.subTest(action=action), self.assertRaises(ValueError):
                studio.validate(action, args)

    def test_timeout_and_close(self):
        folder = self.session()
        with patch.object(studio.time, 'monotonic', side_effect=[10., 15.]), self.assertRaisesRegex(ValueError, '超时'):
            studio.invoke(self.options, 'scene.inspect', {})
        self.assertEqual(list(folder.glob('*.request')), [])
        with patch.object(studio.time, 'sleep', side_effect=lambda _: (folder / 'active.json').unlink()):
            with self.assertRaisesRegex(ValueError, '关闭'):
                studio.invoke(self.options, 'scene.inspect', {})
        self.assertEqual(list(folder.iterdir()), [])

    def test_mcp_stdio(self):
        folder = self.session()

        def reply(_):
            req, = folder.glob('*.request')
            self.assertEqual(json.loads(req.read_text(encoding='utf-8'))['action'], 'scene.inspect')
            req.with_suffix('.json').write_text('{"ok":true,"result":{"actors":[]}}', encoding='utf-8')

        lines = [dict(jsonrpc='2.0', id=1, method='initialize', params={'protocolVersion': '2025-06-18'}),
                 dict(jsonrpc='2.0', method='notifications/initialized'), dict(jsonrpc='2.0', id=2, method='tools/list'),
                 dict(jsonrpc='2.0', id=3, method='tools/call', params={'name': 'mmd_scene_inspect'}),
                 dict(jsonrpc='2.0', id=4, method='tools/call', params={'name': 'mmd_light_set', 'arguments': {'bad': 1}})]
        source = io.StringIO('\n'.join(map(json.dumps, lines)))
        capture = io.StringIO()
        with patch('sys.stdin', source), patch('sys.stdout', capture), patch.object(studio.time, 'sleep', side_effect=reply):
            studio.serve(self.options)
        init, tools, ok, fail = [json.loads(line)['result'] for line in capture.getvalue().splitlines()]
        self.assertEqual(init['protocolVersion'], '2025-06-18')
        self.assertEqual(len(set(tool['name'] for tool in tools['tools'])), len(studio.COMMANDS))
        self.assertFalse(ok['isError'])
        self.assertTrue(fail['isError'])
        self.assertEqual([p.name for p in folder.iterdir()], ['active.json'])
