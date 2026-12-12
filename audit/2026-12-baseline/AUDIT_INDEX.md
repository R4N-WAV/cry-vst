# R4N plugin baseline audit — index

Audit date: 2026-12-11. Machine: Linux x86_64 cloud container (4 cores), no DAW, no Windows/macOS.
Source exported read-only with `git archive` into `src/<repo>`; builds in `work/build`; nothing pushed, no product file changed.

| # | Product | Repo | Audited ref | Commit | PDF | Capture status | Blockers | Next step |
|---|---|---|---|---|---|---|---|---|
| 1 | Anbu | R4N-WAV/anbu | claude/clever-knuth-7syfzn | e57fd34 | pdf/Anbu_Baseline_1.0.0_e57fd34.pdf (PARTIAL) | harness captures (AnbuSnapshot); no DAW | FL Studio capture, fit pipeline missing | done |
| 2 | Atelier | R4N-WAV/Sonic-Lab | claude/clever-knuth-7syfzn | 7fd3cbb | pdf/Atelier_Baseline_1.0.0_7fd3cbb.pdf (PARTIAL) | harness captures, system fonts; no DAW | FL Studio capture | done |
| 3 | Cry | R4N-WAV/cry-vst | claude/hopeful-planck-5msaoa | 08a6bbb | pdf/Cry_Baseline_1.6.0_08a6bbb.pdf (PARTIAL) | SDK-host harness captures; no DAW | lineage split; FL checks pending | done |
| 4 | IH1 | R4N-WAV/ih1 | claude/clever-knuth-7syfzn | bad885d | pdf/IH1_Baseline_1.0.0_bad885d.pdf (PARTIAL) | uitest harness snapshots (software render); no DAW | FL capture with GL; per-effect listening | done |
| 5 | Isai | R4N-WAV/Isai | claude/clever-knuth-7syfzn | 2043922 | pdf/Isai_Baseline_1.0.0_2043922.pdf (PARTIAL) | harness captures, 6 pages; no DAW | main is README-only; trade-dress review | done |
| 6 | Kural | R4N-WAV/Kural | claude/clever-knuth-7syfzn | e7e20c2 | pdf/Kural_Baseline_1.0.0_e7e20c2.pdf (PARTIAL) | harness capture (KuralSnapshot); no DAW | FL capture, real-vocal listening | done |
| 7 | MQ-5 | R4N-WAV/MQ-5 | claude/elegant-pasteur-t7uffl | fa737a0 | pdf/MQ-5_Baseline_0.3.0-beta.2_fa737a0.pdf (PARTIAL) | project real-Windows captures only (Win32 editor) | FL capture; CI artifact host blocked | done |
| 8 | Neethi | R4N-WAV/Neethi | claude/clever-knuth-7syfzn | 5e73ba9 | pdf/Neethi_Baseline_1.0.0_5e73ba9.pdf (PARTIAL) | harness captures (NeethiSnapshot); no DAW | FL Studio capture | done |
| 9 | Thudi | R4N-WAV/thudi | claude/clever-knuth-7syfzn | f05e26f | pdf/Thudi_Baseline_1.0.0_f05e26f.pdf (PARTIAL) | harness captures (thudi_snapshot); no DAW | FL capture; headroom check | done |
| 10 | X-bass (product "X") | R4N-WAV/xbass | claude/clever-knuth-7syfzn | e7ded83 | pdf/X_Baseline_1.0.0_e7ded83.pdf (PARTIAL) | harness captures (xuitest); no DAW | FL capture; VANTA definition | done |

Selection rule: newest branch head that contains all other product branches of the repo (checked with `git merge-base --is-ancestor`).
Exceptions: MQ-5 (elegant-pasteur holds the 0.3.0-beta.2 release); Cry (two lineages — hopeful-planck v1.6.0 engine vs admiring-wright v1.0.0 + listening test).

## Coverage: 10 / 10 PDFs, all PARTIAL
All are PARTIAL for the same reasons: no DAW (FL Studio) capture, no Windows/macOS run, no listening verdict. Every build, test, pluginval run and screenshot listed in a report was produced in this audit on Linux, except MQ-5's UI (project-supplied real-Windows captures; the editor is Win32-only).

## Cross-plugin findings (for the rename)
| Plugin | Manufacturer / plugin code | JUCE / SDK | Version history |
|---|---|---|---|
| Anbu | R4Nx / Anb1 | JUCE 8.0.8 | 1.0.0 |
| Neethi | R4Nx / Nee1 | JUCE 8.0.8 | 1.0.0 |
| Isai | R4Nx / Isa1 | JUCE 8.0.8 | 0.13.0 ("Build 13") → 1.0.0 |
| Kural | R4Nx / Krl1 | JUCE 8.0.8 | 0.2.0 → 1.0.0 |
| Atelier | **R4Nn** / Atlr | JUCE 8.0.9 | 0.4.0 → 1.0.0 |
| Thudi | **R4Nw** / Thdi | JUCE 8.0.4 | 1.0.0 |
| IH1 | **R4nW** / Ih1x | JUCE 9.0.5 | 0.6.0 → 1.0.0 |
| X | **XAud** / XBss | JUCE 9.0.6 | 0.5.2 → 1.0.0 |
| Cry | own FUIDs | VST3 SDK 3.8.1 + VSTGUI | 1.6.0 (launcher manifest at 1.1.0) |
| MQ-5 | own CIDs | VST3 SDK 3.8.1, Win32 editor | 0.3.0-beta.2 |

- Never change these codes or IDs: they identify the plugins in saved FL Studio projects.
- Six products were renumbered to 1.0.0 on 2026-12-06 by release tooling, not by a feature milestone.
- Undocumented "voicing" stages exist in Neethi (de-harsh + bus glue) and Cry (tempo echo + saturation).
- JUCE-based plugins are under AGPLv3 unless a commercial JUCE licence is held.

## Not pushed
Nothing was committed or pushed. Audit outputs live only in this container: `/home/user/R4N_Audit/{pdf,work,INDEX.md}`.
