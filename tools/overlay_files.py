"""The files Crescent stages into the pinned Chromium checkout (as crescent/), by their staged name.

One definition for tools/stage-chromium.py, which copies them, and tools/chromium_build_manifest.py, which checks the staged set before a browser build is
called verified.
"""
from pathlib import Path

# Portable C++ built by the browser too: the sync core, the command layer (issues #64, #69), the snapshot writer, the config core (issue #279), the update core and the blocking pack's manifest, with their tests as smokes. CMake
# files, READMEs and the headless dev Hub and the fake phone stay in the repository.
PORTABLE_DIRECTORIES = ('sync', 'command', 'snapshot', 'config', 'update', 'blocking_pack')
PORTABLE_SUFFIXES = ('.h', '.cc', '.c', '.txt', '.js')  # .js: the snapshot extractor, which the browser embeds
PORTABLE_EXCLUDED = ('CMakeLists.txt', 'dev_hub.cc', 'fake_phone.cc')


def owned_files(root):
    root = Path(root)
    files = {p.relative_to(root / 'chromium/crescent').as_posix(): p
             for p in (root / 'chromium/crescent').rglob('*') if p.is_file()}
    for name in ('model.h', 'model.cc', 'arc_import_impl.h', 'arc_import_result.h'):
        files['native/core/' + name] = root / 'native/core' / name
    for sub in PORTABLE_DIRECTORIES:
        base = root / 'native/core' / sub
        for p in sorted(base.rglob('*')):
            if p.is_file() and p.suffix in PORTABLE_SUFFIXES and p.name not in PORTABLE_EXCLUDED:
                files[f'native/core/{sub}/{p.relative_to(base).as_posix()}'] = p
    # The update core's smokes read their signed fixtures from the staged test folder (CRESCENT_UPDATE_TEST_DIR).
    for p in sorted((root / 'native/core/update/test').glob('*.json')):
        files[f'native/core/update/test/{p.name}'] = p
    # The import smokes read these made-up fixtures when run without a path (CRESCENT_FIXTURES).
    for name in ('arc-sidebar.json', 'import/chrome-snapshot.json'):
        files[f'testdata/fixtures/{name}'] = root / 'fixtures' / name
    # The Prism engine has one source (the approved design); onboarding serves it.
    files['onboarding/prism-engine.js'] = root / 'design/prism-engine.js'
    # Original Crescent illustrations from the approved desktop first-run design.
    for name in ('field-guide.webp', 'tour-poster.jpg', 'travel-pin.webp', 'welcome-tour.mp4'):
        files[f'onboarding/{name}'] = root / 'design/onboarding' / name
    # Share the shipped iOS preview artwork with the desktop first-run picker.
    for name in ('Pixel', 'Aurora'):
        asset = f'Icon{name}Preview'
        files[f'onboarding/{name.lower()}.png'] = (
            root / 'ios/CrescentMobile/Resources/Assets.xcassets' / f'{asset}.imageset' / f'{asset}.png')
    return files
