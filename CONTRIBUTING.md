# Contributing to finterm

**Found a bug or missing data?** [Open an issue](https://github.com/hanlexon/finterm/issues/new/choose)
with your system, the finterm version and what you did. For missing data, attach the
[self-test](README.md#no-data) report. Never post API keys, account numbers or real holdings.

**Have a question or an idea?** Start a [discussion](https://github.com/hanlexon/finterm/discussions).

**Want to write code?** Pick an issue labelled
[good first issue](https://github.com/hanlexon/finterm/labels/good%20first%20issue) or
[help wanted](https://github.com/hanlexon/finterm/labels/help%20wanted), and say there that you are
on it. For anything else, open an issue first, so no work is wasted.

1. Build it: [Build from source](README.md#build-from-source).
2. Turn on the commit hooks, which refuse personal data and secrets:
   `git config core.hooksPath .githooks`
3. Read the conventions in the [development guide](docs/DEVELOPMENT.md). The first one: no fake
   data, ever. A missing value is shown as missing.
4. Run the tests, and add one for what you changed.
5. Open a pull request that does one thing. For a change on screen, add a picture.

Contributions are accepted under the project's licence, [AGPL-3.0](LICENSE).
