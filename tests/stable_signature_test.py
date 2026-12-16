"""Keychain continuity of signed builds (tools/release/stable_signature.py). Nothing is signed."""
import importlib.util
import subprocess
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/release'))
import stable_signature as stable  # noqa: E402

spec = importlib.util.spec_from_file_location('release_verify_keychain', ROOT / 'tools/release/verify.py')
verify = importlib.util.module_from_spec(spec)
spec.loader.exec_module(verify)

TEAM = 'RKS6P2346W'
NAME = f'Developer ID Application: Minyu Gao ({TEAM})'
QA = 'com.crescentbrowser.macos.qa'
# What codesign gives a Developer ID signature by default, and an ad-hoc one (codesign -d -r-).
DEVELOPER_ID = (f'Executable=/x/Crescent Browser.app/Contents/MacOS/Crescent Browser\n'
                f'designated => identifier "{QA}" and anchor apple generic and certificate '
                f'1[field.1.2.840.113635.100.6.2.6] /* exists */ and certificate '
                f'leaf[field.1.2.840.113635.100.6.1.13] /* exists */ and certificate leaf[subject.OU] = {TEAM}\n')
ADHOC = '# designated => cdhash H"ea94e08f4e3c4c5b210e3c4f8391b968585c2d93"\n'
APPLE_DEVELOPMENT = (f'designated => identifier "{QA}" and anchor apple generic and certificate leaf[subject.CN] = '
                     f'"Apple Development: Someone (AB12CD34EF)" and certificate 1[field.1.2.840.113635.100.6.2.1] '
                     '/* exists */\n')
SUBJECT = f'subject=UID={TEAM}, CN={NAME}, OU={TEAM}, O=Minyu Gao, C=SG\n'
OTHER_TEAM = 'ZZZZZZZZZZ'
OTHER_NAME = f'Developer ID Application: Another Company ({OTHER_TEAM})'
OTHER_SUBJECT = f'subject=UID={OTHER_TEAM}, CN={OTHER_NAME}, OU={OTHER_TEAM}, O=Another Company, C=US\n'
RELEASE = '/Users/me/Library/Keychains/crescent-release.keychain-db'
LOGIN = '/Users/me/Library/Keychains/login.keychain-db'


def fake_security(holdings, subjects):
    """A `run` for find_identity: holdings {keychain: [names]}, subjects {name: subject line}."""
    def run(*args, input=None):
        args = list(args)
        if args[:3] == ['security', 'list-keychains', '-d']:
            return SimpleNamespace(stdout=''.join(f'    "{k}"\n' for k in holdings), stderr='', returncode=0)
        if args[:2] == ['security', 'find-identity']:
            names = holdings.get(args[-1], [])
            body = ''.join(f'  {i}) {"AB" * 20} "{n}"\n' for i, n in enumerate(names, 1))
            return SimpleNamespace(stdout=body + f'     {len(names)} valid identities found\n', stderr='', returncode=0)
        if args[:2] == ['security', 'find-certificate']:
            name, keychain = args[4], args[-1]
            held = [n for n in holdings.get(keychain, []) if name in n]
            pem = ''.join(f'-----BEGIN CERTIFICATE-----\n{n}\n-----END CERTIFICATE-----\n' for n in held)
            return SimpleNamespace(stdout=pem, stderr='', returncode=0)
        if args[:2] == ['openssl', 'x509']:
            name = input.split('\n')[1]
            return SimpleNamespace(stdout=subjects[name], stderr='', returncode=0)
        raise AssertionError(args)
    return run


class Requirement(unittest.TestCase):
    def test_a_team_signature_keeps_the_keychain_and_an_adhoc_one_does_not(self):
        self.assertEqual(stable.requirement_problems(DEVELOPER_ID, QA, TEAM), [])
        found = stable.requirement_problems(ADHOC, QA, TEAM)
        self.assertEqual(len(found), 1)
        self.assertIn('code hash', found[0])

    def test_the_requirement_must_name_this_app_and_this_team(self):
        self.assertTrue(stable.requirement_problems(DEVELOPER_ID, 'com.crescentbrowser.macos', TEAM))
        self.assertTrue(stable.requirement_problems(DEVELOPER_ID, QA + '.helper', TEAM))
        self.assertTrue(stable.requirement_problems(DEVELOPER_ID, QA, OTHER_TEAM))
        self.assertTrue(stable.requirement_problems(DEVELOPER_ID.replace(' anchor apple generic and', ''), QA, TEAM))
        self.assertEqual(stable.requirement_problems('Executable=/x\n', QA, TEAM),
                         ['no designated requirement (is it signed?)'])

    def test_a_certificate_named_requirement_is_enough_only_for_the_signers_own_certificate(self):
        signer = 'Apple Development: Someone (AB12CD34EF)'
        self.assertEqual(stable.requirement_problems(APPLE_DEVELOPMENT, QA, TEAM, team_in_requirement=False,
                                                     certificate_name=signer), [])
        self.assertTrue(stable.requirement_problems(APPLE_DEVELOPMENT, QA, TEAM, certificate_name=signer))
        for name in (None, 'Not The Signer', NAME):
            with self.subTest(name):
                self.assertTrue(stable.requirement_problems(APPLE_DEVELOPMENT, QA, TEAM, team_in_requirement=False,
                                                            certificate_name=name))

    def test_only_operative_clauses_count(self):
        # Review finding: the bundle ID and team inside a comment, `anchor apple` (Apple's own code, which a
        # Developer ID build does not meet), a clause the next build may not meet, an `or` at the top level.
        hidden = (f'designated => identifier "com.example.other" and anchor apple generic and certificate '
                  f'leaf[subject.OU] = {OTHER_TEAM} /* identifier "{QA}" certificate leaf[subject.OU] = {TEAM} */')
        self.assertTrue(any('bundle ID' in p for p in stable.requirement_problems(hidden, QA, TEAM)))
        self.assertTrue(any(f'team {TEAM}' in p for p in stable.requirement_problems(hidden, QA, TEAM)))
        apple = f'designated => identifier "{QA}" and anchor apple and certificate leaf[subject.OU] = {TEAM}'
        self.assertTrue(stable.requirement_problems(apple, QA, TEAM))
        extra = DEVELOPER_ID.rstrip('\n') + ' and info [CFBundleVersion] = "157"\n'
        self.assertTrue(any('may not meet' in p for p in stable.requirement_problems(extra, QA, TEAM)))
        two_ids = DEVELOPER_ID.rstrip('\n') + ' and identifier "com.example.other"\n'
        self.assertTrue(stable.requirement_problems(two_ids, QA, TEAM))
        either = f'designated => identifier "{QA}" or anchor apple generic and certificate leaf[subject.OU] = {TEAM}'
        self.assertTrue(any('"or"' in p for p in stable.requirement_problems(either, QA, TEAM)))
        quoted = DEVELOPER_ID.replace(f'= {TEAM}', f'= "{TEAM}"')
        self.assertEqual(stable.requirement_problems(quoted, QA, TEAM), [])

    def test_a_team_named_only_inside_an_alternative_is_not_trusted(self):
        # A custom requirement like Arc's names the team in one of two alternatives; only codesign's own
        # Developer ID form, with the team as a top-level clause, is accepted.
        custom = (f'designated => anchor apple generic and identifier "{QA}" and (certificate '
                  f'leaf[field.1.2.840.113635.100.6.1.9] /* exists */ or certificate 1[field.1.2.840.113635.100.6.2.6] '
                  f'/* exists */ and certificate leaf[field.1.2.840.113635.100.6.1.13] /* exists */ and certificate '
                  f'leaf[subject.OU] = {TEAM})')
        self.assertEqual(stable.clauses(custom.removeprefix('designated => '))[-1][:13], '( certificate')
        self.assertTrue(stable.requirement_problems(custom, QA, TEAM))

    def test_release_verifier_refuses_what_would_ask_again_after_an_update(self):
        good = DEVELOPER_ID.replace(QA, 'com.crescentbrowser.macos')
        verify.check_keychain_continuity(good, TEAM)
        for text in (ADHOC, DEVELOPER_ID, good.replace(TEAM, OTHER_TEAM),
                     APPLE_DEVELOPMENT.replace(QA, 'com.crescentbrowser.macos')):
            with self.subTest(text[:40]), self.assertRaisesRegex(ValueError, 'keychain password'):
                verify.check_keychain_continuity(text, TEAM)


class Display(unittest.TestCase):
    def test_signer_and_certificate_names(self):
        team = stable.signer(f'Identifier={QA}\nCodeDirectory v=20500 size=1 flags=0x0(none) hashes=1+7\n'
                             f'Authority={NAME}\nAuthority=Developer ID Certification Authority\n'
                             f'TeamIdentifier={TEAM}\n')
        self.assertEqual(team, {'adhoc': False, 'team': TEAM, 'authority': NAME})
        adhoc = stable.signer('CodeDirectory v=20400 size=1 flags=0x2(adhoc) hashes=1+7\nSignature=adhoc\n'
                              'TeamIdentifier=not set\n')
        self.assertEqual(adhoc, {'adhoc': True, 'team': None, 'authority': None})
        self.assertEqual(stable.certificate_names(SUBJECT), {'CN': NAME, 'OU': TEAM})
        self.assertEqual(stable.certificate_names(f'subject= /UID={TEAM}/CN={NAME}/OU={TEAM}/O=Minyu Gao/C=SG'),
                         {'CN': NAME, 'OU': TEAM})
        self.assertEqual(stable.certificate_names('subject=CN=A, O=Foo, Inc., OU=X1Y2Z3W4V5'),
                         {'CN': 'A', 'OU': 'X1Y2Z3W4V5'})
        self.assertEqual(stable.identities(f'  1) {"0A" * 20} "{NAME}"\n  2) {"0B" * 20} "{OTHER_NAME}"\n'),
                         [NAME, OTHER_NAME])


class FindIdentity(unittest.TestCase):
    subjects = {NAME: SUBJECT, OTHER_NAME: OTHER_SUBJECT}

    def find(self, name, team, holdings, unlocked=True):
        return stable.find_identity(name, team, run=fake_security(holdings, self.subjects),
                                    unlocked=lambda keychain: unlocked)

    def test_the_crescent_identity_in_an_unlocked_keychain(self):
        found = self.find(NAME, TEAM, {RELEASE: [NAME], LOGIN: [OTHER_NAME]})
        self.assertEqual(found, {'name': NAME, 'team': TEAM, 'keychain': RELEASE})

    def test_another_teams_identity_is_refused_before_anything_is_signed(self):
        with self.assertRaisesRegex(stable.IdentityError, f'belongs to team {OTHER_TEAM}, not {TEAM}'):
            self.find(OTHER_NAME, TEAM, {RELEASE: [NAME], LOGIN: [OTHER_NAME]})

    def test_a_locked_keychain_stops_with_how_to_unlock_it_and_never_prompts(self):
        with self.assertRaisesRegex(stable.IdentityError, 'locked.*security unlock-keychain .*crescent-release'):
            self.find(NAME, TEAM, {RELEASE: [NAME]}, unlocked=False)
        with self.assertRaisesRegex(stable.IdentityError, 'unreadable'):
            self.find(NAME, TEAM, {RELEASE: [NAME]}, unlocked=None)

    def test_missing_ambiguous_and_vague_identities(self):
        with self.assertRaisesRegex(stable.IdentityError, 'No valid code-signing identity'):
            self.find(NAME, TEAM, {LOGIN: [OTHER_NAME]})
        with self.assertRaisesRegex(stable.IdentityError, 'more than one keychain'):
            self.find(NAME, TEAM, {RELEASE: [NAME], LOGIN: [NAME]})
        for name in ('-', 'AB' * 20, ''):
            with self.subTest(name), self.assertRaisesRegex(stable.IdentityError, 'in full'):
                self.find(name, TEAM, {RELEASE: [NAME]})
        for team in ('', 'rks6p2346w', 'RKS6P2346', None):
            with self.subTest(team), self.assertRaisesRegex(stable.IdentityError, 'team ID'):
                self.find(NAME, team, {RELEASE: [NAME]})
        # A name that only starts the same way is not the identity.
        with self.assertRaisesRegex(stable.IdentityError, 'No valid code-signing identity'):
            self.find('Developer ID Application: Minyu Gao', TEAM, {RELEASE: [NAME]})

    def test_signed_problems_reads_who_signed_and_the_requirement(self):
        identity = {'name': NAME, 'team': TEAM, 'keychain': RELEASE}

        def run(*args, input=None):
            if '-dv' in args:
                return SimpleNamespace(stdout='', stderr=f'Authority={NAME}\nTeamIdentifier={TEAM}\n', returncode=0)
            return SimpleNamespace(stdout=DEVELOPER_ID, stderr='', returncode=0)
        self.assertEqual(stable.signed_problems(Path('/x/Crescent Browser.app'), QA, identity, run=run), [])

        def adhoc(*args, input=None):
            if '-dv' in args:
                return SimpleNamespace(stdout='', stderr='Signature=adhoc\nTeamIdentifier=not set\n', returncode=0)
            return SimpleNamespace(stdout=ADHOC, stderr='', returncode=0)
        found = stable.signed_problems(Path('/x/Crescent Browser.app'), QA, identity, run=adhoc)
        self.assertTrue(any('ad-hoc' in p for p in found) and any('code hash' in p for p in found), found)

    @unittest.skipUnless(sys.platform == 'darwin', 'macOS keychain API')
    def test_lock_state_of_a_missing_keychain_is_unknown_not_unlocked(self):
        self.assertIsNot(stable.keychain_unlocked('/nonexistent/none.keychain-db'), True)


class Scripts(unittest.TestCase):
    def test_identity_and_team_go_together(self):
        for extra in (['--identity', NAME], ['--team-id', TEAM]):
            with self.subTest(extra):
                done = subprocess.run([sys.executable, str(ROOT / 'tools/package-macos-dev.py'), '--qa', *extra,
                                       '--output', '/nonexistent/x.app'], capture_output=True, text=True)
                self.assertEqual(done.returncode, 2)
                self.assertIn('--identity and --team-id go together', done.stderr)

    def test_the_packager_refuses_the_releases_file_name(self):
        for name in ('Crescent Browser.app', 'crescent browser.APP'):
            with self.subTest(name):
                done = subprocess.run([sys.executable, str(ROOT / 'tools/package-macos-dev.py'), '--output',
                                       '/nonexistent/' + name], capture_output=True, text=True)
                self.assertNotEqual(done.returncode, 0)
                self.assertIn('belongs to the release', done.stderr)
                self.assertIn('Crescent Dev.app', done.stderr)

    def test_the_qa_installer_refuses_adhoc_unless_allowed(self):
        text = (ROOT / 'tools/install-qa-app.py').read_text()
        self.assertIn("if not args.allow_adhoc:", text)
        self.assertLess(text.index("if not args.allow_adhoc:"), text.index('rename_exclusive(staged, target)'))


if __name__ == '__main__':
    unittest.main()
