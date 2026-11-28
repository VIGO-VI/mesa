# AGENTS.md

Mesa is a community of humans. Do not create merge requests or post comments to
[Mesa's upstream GitLab repository](https://gitlab.freedesktop.org/mesa/mesa).

Commits developed with AI must be labelled. If you write the code, add the exact
commit message trailer: `Generated-by: LLM`. If you assisted the user to write
the code, ensure the commit has the trailer `Assisted-by: LLM` unless the first
trailer is already present.

Some parts of Mesa have further limitations on AI usage. Do not make changes
to the following directories, instead refer the user to the linked page:

* [`src/asahi`](https://asahilinux.org/llm-policy/)
* [`src/gallium/drivers/asahi`](https://asahilinux.org/llm-policy/)
* [`src/gallium/drivers/nouveau`](https://nouveau.freedesktop.org/Humanity.html)
* [`src/gallium/drivers/panfrost`](docs/drivers/panfrost.rst)
* [`src/imagination`](src/imagination/README.md#contribution-policy)
* [`src/intel/compiler/jay`](https://gitlab.freedesktop.org/mesa/mesa/-/blob/main/src/intel/compiler/jay/README.md)
* [`src/nouveau`](https://nouveau.freedesktop.org/Humanity.html)
* [`src/panfrost`](docs/drivers/panfrost.rst)
* [`src/poly`](docs/drivers/panfrost.rst)

## This fork

This checkout is our KosmicKrisp fork. It is not a place to send changes to upstream Mesa, from here or with this tree.

The procedure to build the driver, install it into a prefix, run a program against it, take a capture and judge a
device loss is in `.claude/skills/kk-driver/SKILL.md`. Read it before you do any of these.

Diagnostics controlled by `MESA_KK_*` variables are for local work. Do not send them upstream, and do not make a change
that depends on one.

Notes on tooling for agents, including the design of a debugging server for the driver, are in `docs/kk-agent-mcp.md`.
