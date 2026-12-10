# Data

Both datasets here are the same Cranfield and AP News collections from the CS 410 MPs. Only the data files are reused, not any MP code.

Each dataset has three files:

- name.dat is the documents, one per line. A document's id is its line number, starting from 0.
- name-queries.txt is the queries, one per line.
- name-qrels.txt is the relevance judgments. Each line is "query_id doc_id grade", and any grade above 0 means relevant.

stopwords.txt is the stopword list both datasets use.

Query ids go by line number. Cranfield's start at 1 and AP News's start at 0. The evaluate tool figures that out from the qrels file on its own, but you can set it with --qid-start if you need to.

## Cranfield

This one is included in the repo. It's 1,400 aeronautics abstracts, 225 queries, and relevance grades from 1 to 4. It's small, so the demo and tests work right after you clone. cranfield/README.md says where it came from.

## AP News

This one isn't included because it's about 440 MiB, which is too big for GitHub, and the articles aren't mine to redistribute. It's 164,465 Associated Press articles with 100 queries, and 99 of the queries have relevance judgments. To use it, put these files in data/apnews/:

- apnews.dat
- apnews-queries.txt
- apnews-qrels.txt

Then run ./scripts/apnews.sh.
