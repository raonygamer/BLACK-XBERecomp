"""Build the indexed game pack from the reviewed transcript."""
import argparse
import json
from pathlib import Path
from tempfile import NamedTemporaryFile


def group_words(words):
    groups = []
    for word in words:
        if groups:
            line = groups[-1]
            length = sum(len(w["text"]) + 1 for w in line)
            if (length + len(word["text"]) > 74 or
                    len(line) >= 4 and line[-1]["text"].endswith((".", "?", "!")) or
                    word["start_ms"] - line[-1]["end_ms"] >= 720):
                groups.append([])
        else:
            groups.append([])
        groups[-1].append(word)
    return [dict(start_ms=g[0]["start_ms"], end_ms=g[-1]["end_ms"],
                 text=" ".join(w["text"] for w in g), words=g) for g in groups]


def validate(track, duration):
    last = 0
    for cue in track["cues"]:
        assert last <= cue["start_ms"] < cue["end_ms"] <= duration
        last = cue["end_ms"]
        prev = cue["start_ms"]
        for word in cue["words"]:
            assert prev <= word["start_ms"] < word["end_ms"] <= last
            prev = word["end_ms"]
        if cue["words"]:
            assert cue["text"].split() == " ".join(w["text"] for w in cue["words"]).split()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("transcript", "output"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    master = json.loads(args.transcript.read_text())["clips"]
    pack = dict(format="black-subtitles", version=1, edition="Black (USA), Xbox",
                time_unit="milliseconds", time_origin="clip_start", intervals="start_inclusive_end_exclusive",
                clip_index_base=0, fallback_language="en")
    banks = {}
    for key, c in sorted(master.items(), key=lambda item: (item[1]["bank"], item[1]["clip_index"])):
        bank = banks.setdefault(c["bank"], dict(name=c["mission"], spoken_language=c["language"], clips=[]))
        assert c["clip_index"] == len(bank["clips"])
        cues = [dict(q, words=[w for w in c["english_words"] if q["start_ms"] <= w["start_ms"] < q["end_ms"]])
                for q in c["english_cues"]]
        assert [w for q in cues for w in q["words"]] == c["english_words"]
        tracks = {"en": dict(word_timing=c["english_word_timing"], cues=cues)}
        if c["language"] == "ru":
            ru = group_words(c["spoken_words"])
            if not ru:
                label = {"vocalization": "[Возглас]", "unclear": "[Неразборчиво]"}[c["status"]]
                ru = [dict(cues[0], text=label, words=[])]
            tracks["ru"] = dict(word_timing=c["spoken_word_timing"], cues=ru)
        for track in tracks.values():
            validate(track, c["duration_ms"])
        meta = {k: v for k, v in c.items() if v is not None and
                (k.startswith("speaker") or k in ("duration_ms", "category_uids", "voice_uid", "speech_table_indices"))}
        bank["clips"].append(dict(id=key, **meta, tracks=tracks))
    pack["banks"] = banks
    with NamedTemporaryFile("w", encoding="utf-8", dir=args.output.parent, delete=False) as out:
        json.dump(pack, out, indent=1, ensure_ascii=False)
        out.write("\n")
    Path(out.name).replace(args.output)


if __name__ == "__main__":
    main()
