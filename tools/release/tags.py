"""The tag families of desktop releases: one definition, for every release tool.

A NEW desktop release is started only from `desktop-vMAJOR.MINOR.PATCH` (the owner's decision of 2026-12-15, from
`desktop-v0.1.1` on). The first release, `browser-v0.1.0`, was published under the old name `browser-vMAJOR.MINOR.PATCH`,
and releases are never renamed or deleted (a deleted release lowers the rollback floor), so the old family stays in the
HISTORY: everything that looks at earlier releases (the build-number floor, the one-outstanding-draft rule, the website's
newest-stable-desktop choice) reads both families, while everything that makes a release accepts only the new one.

  new_version(tag)      'vX.Y.Z' for a desktop-v tag, else None         (release-making code: source.py, assemble.py, ...)
  history_version(tag)  'vX.Y.Z' for a desktop-v or a browser-v tag     (code that reads earlier releases)
  new_bare_version(tag) 'X.Y.Z' for a desktop-v tag, else ValueError     (the version the app and its manifest carry)
  tag_for(version)      'desktop-v' + version                            (the tag a release of this version is made under)

Installer names, release titles and the version inside the app carry the bare version and never the tag prefix, so they
are the same under both families. tools/release/select-desktop-release.mjs holds the same two families for the website.
"""
import re

NEW_PREFIX = 'desktop-'
LEGACY_PREFIX = 'browser-'  # the first release's name (browser-v0.1.0); no new release is made under it
# Each part is 0 or up to five digits without a leading zero: the rule make_dmg.py applies to the version after the build,
# checked here so a tag such as desktop-v0.01.1 is refused before hours of building rather than after.
PART = '(?:0|[1-9][0-9]{0,4})'
VERSION = r'v' + PART + r'\.' + PART + r'\.' + PART
NEW_TAG = re.compile(re.escape(NEW_PREFIX) + '(' + VERSION + ')')
LEGACY_TAG = re.compile(re.escape(LEGACY_PREFIX) + '(' + VERSION + ')')


def new_version(tag):
    """'vMAJOR.MINOR.PATCH' when `tag` is a stable desktop-v tag (the only kind a new release is started from), else None."""
    match = NEW_TAG.fullmatch(tag) if isinstance(tag, str) else None
    return match[1] if match else None


def legacy_version(tag):
    """'vMAJOR.MINOR.PATCH' when `tag` is an old-family browser-v tag (a release that already exists), else None."""
    match = LEGACY_TAG.fullmatch(tag) if isinstance(tag, str) else None
    return match[1] if match else None


def history_version(tag):
    """'vMAJOR.MINOR.PATCH' when `tag` names a desktop release of either family, else None. For reading releases that
    exist; never for making one."""
    return new_version(tag) or legacy_version(tag)


def tag_for(version):
    """The tag a release of `version` ('0.1.1', without the v) is made under."""
    return NEW_PREFIX + 'v' + version


def new_bare_version(tag):
    """MAJOR.MINOR.PATCH (no v), as the app and the update manifest carry it, of a tag a NEW release is made under;
    ValueError for any other tag, browser-v included."""
    version = new_version(tag)
    if not version:
        raise ValueError(f'Only stable desktop-vMAJOR.MINOR.PATCH tags make a desktop release (got {tag!r}).')
    return version[1:]
