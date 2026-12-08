import importlib.util
from pathlib import Path
import plistlib
import tempfile
import unittest
from unittest.mock import patch

SPEC = importlib.util.spec_from_file_location('provisioning', Path(__file__).parents[1] / 'prepare-macos-provisioning.py')
provisioning = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(provisioning)


class ProvisioningTests(unittest.TestCase):
    def test_launchd_configuration_uses_argument_array_and_nonroot_account(self):
        requirement = 'identifier "example<&>" and anchor apple'
        config = provisioning.launchd_config(requirement, '_voxmask')
        decoded = plistlib.loads(plistlib.dumps(config))
        self.assertEqual(decoded['ProgramArguments'][2], requirement)
        self.assertEqual(decoded['UserName'], '_voxmask')
        self.assertEqual(decoded['MachServices'], {'local.voxmask.producer': True})
        self.assertEqual(decoded['Umask'], 0o077)

    def test_rejects_unsafe_or_shared_accounts(self):
        for account in ('root', '_root', '0', '_coreaudiod', '_nobody', '_bad\nname'):
            with self.subTest(account=account), self.assertRaises(ValueError):
                provisioning.launchd_config('anchor apple', account)

    def test_rejects_empty_oversized_and_nul_policy(self):
        for requirement in ('', ' ', 'a\0b', 'x' * 8193):
            with self.assertRaises(ValueError):
                provisioning.launchd_config(requirement, '_voxmask')

    def test_detects_modified_missing_and_extra_files(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            payload = root / 'payload'
            payload.write_bytes(b'original')
            expected = provisioning.inventory(root)
            provisioning.check_inventory(root, expected)
            payload.write_bytes(b'changed')
            with self.assertRaises(ValueError):
                provisioning.check_inventory(root, expected)
            payload.unlink()
            with self.assertRaises(ValueError):
                provisioning.check_inventory(root, expected)
            payload.write_bytes(b'original')
            (root / 'extra').write_bytes(b'extra')
            with self.assertRaises(ValueError):
                provisioning.check_inventory(root, expected)

    def test_rejects_file_and_directory_symlinks(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'target').write_bytes(b'data')
            (root / 'link').symlink_to(root / 'target')
            with self.assertRaises(ValueError):
                provisioning.inventory(root)
            (root / 'link').unlink()
            (root / 'link').symlink_to(root, target_is_directory=True)
            with self.assertRaises(ValueError):
                provisioning.inventory(root)

    def test_rejects_inventory_traversal(self):
        with tempfile.TemporaryDirectory() as directory:
            for key in ('../secret', '/secret', 'a/../secret', 'a\\secret', 123):
                with self.subTest(key=key), self.assertRaises(ValueError):
                    provisioning.check_inventory(Path(directory), {key: 'a' * 64})

    def test_refuses_to_overwrite_existing_package_before_running_commands(self):
        with tempfile.TemporaryDirectory() as directory, patch.object(provisioning, 'run') as run:
            with self.assertRaises(ValueError):
                provisioning.prepare(Path(directory), Path('/candidate'), '_voxmask')
            run.assert_not_called()

    def test_snapshots_installed_driver_without_changing_source(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            installed = root / 'installed'
            installed.mkdir()
            (installed / 'binary').write_bytes(b'installed bytes')
            output = root / 'package'
            output.mkdir()
            before = provisioning.inventory(installed)
            with patch.object(provisioning, 'HAL_DEST', str(installed)), patch.object(provisioning, 'run') as run:
                self.assertTrue(provisioning.snapshot_installed(output))
                run.assert_called_once()
            self.assertEqual(provisioning.inventory(installed), before)
            self.assertEqual(provisioning.inventory(output / 'rollback/VoxMaskSilent.driver'), before)

    def test_absent_installed_driver_needs_no_snapshot(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with patch.object(provisioning, 'HAL_DEST', str(root / 'absent')), patch.object(provisioning, 'run') as run:
                self.assertFalse(provisioning.snapshot_installed(root))
                run.assert_not_called()


if __name__ == '__main__':
    unittest.main()
