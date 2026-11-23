# Data

All collections use the same simple text formats:

| File | Format |
|---|---|
| `<name>.dat` | Line corpus: one document per line. A document's id is its 0-based line number. |
| `<name>-queries.txt` | One query per line. |
| `<name>-qrels.txt` | Relevance judgments, one per line: `query_id doc_id grade`. A grade > 0 means relevant. |
| `stopwords.txt` | Stopword list shared by both collections, one word per line. |

Query ids are assigned by line number, starting from the smallest query id in
the qrels file: 1 for Cranfield, 0 for AP News. `bin/evaluate` picks the
starting id automatically; `--qid-start N` overrides it.

## Cranfield (included)

`cranfield/`: 1,400 aeronautics abstracts, 225 queries, graded judgments
(1 to 4). It is small enough to commit, so the demo and tests work right
after cloning. See `cranfield/README.md` for its source.

## AP News (not included)

`apnews/`: 164,465 Associated Press news articles (~440 MB), 100 queries,
99 of them with binary relevance judgments. It is too large for git and is
listed in `.gitignore`. To use it, place these files in `data/apnews/`:

```
data/apnews/apnews.dat
data/apnews/apnews-queries.txt
data/apnews/apnews-qrels.txt
```

and run `scripts/apnews.sh`.
