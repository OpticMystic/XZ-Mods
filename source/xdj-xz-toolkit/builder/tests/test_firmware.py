import tempfile
from pathlib import Path
import unittest
from builder import firmware

class FirmwareTests(unittest.TestCase):
    def test_sector_roundtrip_and_iso_members(self):
        with tempfile.TemporaryDirectory() as temporary:
            root=Path(temporary);tree=root/'tree'
            (root/'runtime').mkdir()
            runtime=root/'runtime'/'runtime.so';runtime.write_bytes(b'fixture-runtime')
            receiver=root/'runtime'/'receiver.so';receiver.write_bytes(b'fixture-receiver')
            bootstrap=root/'bootstrap.sh';bootstrap.write_bytes(b'#!/bin/sh\necho fixture\n')
            key=bytes(range(32))
            expected=firmware.stage_payload(tree,b'fixture-application',runtime,receiver,bootstrap)
            image=firmware.author_image(tree,key)
            self.assertEqual(len(image)%512,0)
            result=firmware.verify_image(image,key,expected)
            self.assertEqual(result['verified_files'],len(expected))
            self.assertEqual(expected['live-insert'],b'wait\n')
            with self.assertRaises(ValueError):firmware.verify_image(image,bytes(32),expected)
            with self.assertRaises(ValueError):firmware.verify_image(image,key,{'rbp.patched':b'changed'})
    def test_live_insert_policy_values(self):
        with tempfile.TemporaryDirectory() as temporary:
            root=Path(temporary)
            (root/'runtime').mkdir()
            runtime=root/'runtime'/'runtime.so';runtime.write_bytes(b'fixture-runtime')
            receiver=root/'runtime'/'receiver.so';receiver.write_bytes(b'fixture-receiver')
            bootstrap=root/'bootstrap.sh';bootstrap.write_bytes(b'#!/bin/sh\necho fixture\n')
            self.assertEqual(firmware.stage_payload(root/'wait',b'app',runtime,receiver,bootstrap)['live-insert'],b'wait\n')
            self.assertEqual(firmware.stage_payload(root/'now',b'app',runtime,receiver,bootstrap,live_insert='now')['live-insert'],b'now\n')
            with self.assertRaises(ValueError):
                firmware.stage_payload(root/'bad',b'app',runtime,receiver,bootstrap,live_insert='later')
    def test_unknown_firmware_rejected(self):
        with self.assertRaises(ValueError):firmware.patched_application(b'unknown')
    def test_empty_key_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            path=Path(temporary)/'key';path.write_bytes(b'')
            with self.assertRaises(ValueError):firmware.effective_key(path)

if __name__=='__main__':unittest.main()
