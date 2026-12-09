# makes n fake queries out of random words from random documents, for speed
# tests that need more (and more varied) queries than the real query file has.
# they have no relevance judgments, so they're only good for timing
#
#   LC_ALL=C awk -v n=2000 -v docs=164465 -v seed=42 -f scripts/gen_queries.awk \
#       data/stopwords.txt data/apnews/apnews.dat > queries.txt
#
# each query is 2 to 5 words picked from one random document (stopwords
# removed, split the same way the tokenizer does). it uses its own random
# number generator (park-miller) instead of awk's rand(), so every awk on every
# os gives the exact same queries for the same seed

function rnd() {
    state = (state * 16807) % 2147483647
    return state / 2147483647
}

BEGIN {
    state = seed
    # pick the document and the number of words for every query up front
    for (q = 0; q < n; q++) {
        line = 1 + int(rnd() * docs)
        from[line] = (line in from) ? from[line] " " q : q
        nwords[q] = 2 + int(rnd() * 4)
    }
}

FNR == NR { stop[$1] = 1; next }  # the first file is the stopword list

FNR in from {
    text = tolower($0)
    gsub(/[^a-z0-9]+/, " ", text)
    nt = 0
    split(text, words, " ")
    for (i = 1; i in words; i++) {
        if (words[i] != "" && !(words[i] in stop)) terms[++nt] = words[i]
    }
    split(from[FNR], qs, " ")
    for (j = 1; j in qs; j++) {
        query = ""
        for (k = 0; k < nwords[qs[j]] && nt > 0; k++) {
            query = query (query == "" ? "" : " ") terms[1 + int(rnd() * nt)]
        }
        out[qs[j]] = query
    }
    delete words
    delete terms
    delete qs
}

END {
    for (q = 0; q < n; q++) print out[q]
}
