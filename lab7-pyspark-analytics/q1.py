import sys
from pyspark import SparkContext
from itertools import combinations

if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(1)

    input_file = sys.argv[1]

    sc = SparkContext(appName="MoviePairs")
    lines = sc.textFile(input_file)
    pairs = (
        lines
        .map(lambda line: sorted(set(line.strip().split(","))))
        .flatMap(lambda movies: [
            (m1, m2) for m1, m2 in combinations(movies, 2) if m1 < m2
        ])
    )

    pair_counts = (
        pairs
        .map(lambda pair: (pair, 1))
        .reduceByKey(lambda a, b: a + b)
    )

    top5 = (
        pair_counts
        .sortBy(lambda x: (-x[1], x[0][0], x[0][1]))
        .take(5)
    )

    for ((m1, m2), count) in top5:
        print(f"{m1}, {m2}, {count}")
    sc.stop()