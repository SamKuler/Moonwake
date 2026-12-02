# Contributing to Moonwake

Thank you for contributing code, tests, built-in skins, resources, or documentation to Moonwake. Before submitting a pull request, review the licensing model and contribution process below.

## 1. Distribution Licences and the CLA

Moonwake supports two distribution channels:

- **Open-source distribution on GitHub:** The repository's source code, tests, and built-in skins are released under the [GNU Affero General Public License v3.0 only](LICENSE) (`AGPL-3.0-only`).
- **Official commercial / Mac App Store distribution:** Maintainer **Sam Kuler** distributes official builds under rights in their own work and the contribution and third-party permissions they have obtained. Use of JUCE is governed by the applicable JUCE EULA, including the Starter tier where eligible. Store end-user terms apply according to the distribution arrangements.

**Contributions of code, tests, build scripts, built-in skins, resources, and documentation require explicit acceptance of a specific version of [CLA.md](CLA.md) by the relevant rights holders or their authorized representatives before merging.** The CLA permits the Maintainer to use and distribute contributions under the project's open-source licences and commercial or proprietary terms. Contributors retain their copyright. Section 4 covers ordinary issue reports, discussion, and reference materials.

### Skin API Directory Licences

The following directories retain their own distribution licences, as described in the [README](README.md#许可):

- Documentation in `docs/skin-api/`: `CC BY 4.0`
- JSON schemas in `docs/skin-api/schema/`: `MIT`
- Example package in `docs/skin-api/examples/CompleteThirdParty/`: `MIT`

Contributions to these directories follow the same CLA acceptance process. The directory licences define their public distribution terms. Independently distributed third-party skins that users install themselves use the licences declared by their authors. Including a skin in this repository follows the contribution process above.

## 2. Third-Party Materials

Discuss new third-party code, libraries, fonts, icons, or media with the Maintainer before introducing them. In the pull request, identify the source URL, upstream version or commit, affected files, modifications, accurate SPDX licence identifier where available, full licence text, and attribution requirements. Include the original text of custom licences and additional restrictions.

For copyleft dependencies such as `GPL`, `AGPL`, and `LGPL`, assess the specific licence version, linking method, source-distribution and relinking obligations, and compatibility with the open-source and commercial distribution channels. Describe relevant patent terms and the permitted uses of proprietary materials separately.

Third-party materials remain subject to their original licences. The CLA covers only rights the contributor is entitled to grant, and approval to include a dependency must be supported by sufficient upstream permissions. Preserve required copyright notices, licence texts, and NOTICE files when merging.

## 3. Development and Submission

Follow the repository's engineering and verification requirements:

- **Engineering conventions and directory responsibilities:** See [AGENTS.md](AGENTS.md), including C++20, macOS priorities, real-time audio constraints, and Skin API requirements.
- **Build and tests:** Follow the [build instructions](README.md#构建运行与测试), configure in a separate `build/` directory, and run the complete `ctest --test-dir build --output-on-failure` suite.
- **Skin API changes:** Changes to skin interfaces, schemas, layouts, or the public component catalogue require the corresponding `MoonwakeSkinTool` commands to generate schemas, validate the example, and verify the documentation.
- **Commit conventions:** Use Conventional Commits, such as `feat: ...`, `fix: ...`, `docs: ...`, or `test: ...`. Run `git diff --check` before committing. Keep build output, `.DS_Store`, and local runtime data out of commits.
- **Pull request description:** Explain the purpose, behaviour changes, verification results, and third-party materials. Complete the CLA acceptance process in Section 5.

## 4. Reference Materials and AI-Assisted Contributions

Issue reports and general discussion can be submitted directly. Identify the source of quoted third-party examples, logs, or materials supplied only for analysis, and mark them `For reference only — Not a Contribution`. Incorporating code or resources from those materials requires a separate rights review and the applicable contribution acceptance. Remove credentials and personal information from logs before uploading them.

When using AI tools to assist with a contribution, identify the tools and the principal portions affected in the pull request. Contributors are responsible for human review, appropriate verification, checking that the tool's output terms permit the project's intended uses, and disclosing known third-party content and restrictions. Section 2 also applies to third-party materials included in generated output. Rights declarations must reflect the rights the contributor actually holds or is authorized to grant.

## 5. CLA Acceptance and Records

The current Agreement is **version 1.0, dated 2026-12-02**. Read [CLA.md](CLA.md) on the target branch, then post the following statement in the pull request description or a comment from your own account. Include a permanent link to the Agreement at the commit you reviewed. The pull request that first introduces the Agreement may link to its text at a fixed commit in that pull request.

```text
I have read and agree to the Moonwake Contributor License Agreement, version 1.0 dated 2026-12-02, for my contributions in this pull request.
CLA text: <permanent link to CLA.md at the reviewed commit>
```

Jointly authored pull requests require acceptance from each relevant rights holder, or an authorized representative must identify the parties and rights covered by their authority. When contributing on behalf of a company or employer, identify the entity and confirm your signing authority. Provide sensitive authorization documents through a private channel agreed with the Maintainer.

Before merging, the Maintainer verifies and retains the signer's account identity, statement link, acceptance timestamp, Agreement version and permanent text link, and the covered pull request and merged commits. An automated signing service should retain equivalent information. Records are used for authorization verification, contribution provenance, and rights-related disputes. Include only necessary information in public pull requests.

Acceptance covering earlier contributions must separately identify the relevant pull requests or commit ranges. Later Agreement versions apply to contributions for which that version is explicitly accepted; existing grants continue under the accepted version. For signing questions, employer authorization, or rights concerns, contact [SamKuler](https://github.com/SamKuler) through the repository and arrange a suitable channel before sending sensitive materials.
