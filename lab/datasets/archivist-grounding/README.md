# Grounding benchmark

Short single-message cases for `archivist-lab formation` (see
`frontend/src/Core/Domains/Lab/LAB.md`, "Formation benchmark"). Each case
carries `proposals`, statements a model could propose, labelled `supported`
(the message says it) or not, and `contradicts` (it says the opposite).
`acceptableAs` names a label under which an unsupported proposal is right
(a story's fact kept as fiction). `bad` lists words that make a kept memory
wrong, with `unless` words (and `unlessType`) that make it right, so a real
model's answers can be scored too. `expected` and `forbidden` work as in
`archivist-formation`.

Categories: negation, reversed relations, reports-to, number direction,
considered vs chosen, conditionals, used-to, might, cancelled, belief vs
fact, quantifiers, attribution, fiction, quoted statements, corrections,
units, multiple facts in one message, plain paraphrases (traps for
over-refusal) and a question (abstention).

`generate.py` writes `dev.json` and `heldout.json` (run it in this folder).
Both splits were written before any check was built, by the same author
who then wrote the checks, so held-out results are not independent. Version
2 added `acceptableAs`/`unlessType` after the real-model runs showed that a
story's fact labelled "fact" is better kept as fiction; that change was
made after held-out had been run, so held-out is spent for that decision.
