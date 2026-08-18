import sys
from pyspark.sql import SparkSession
from pyspark.sql.functions import col, count, countDistinct, sum as spark_sum, when
import pyspark.sql.functions as F

if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(1)

    input_file = sys.argv[1]

    spark = SparkSession.builder.appName("FraudDetection").getOrCreate()

    df = spark.read.csv(input_file, header=False, inferSchema=True)
    df = df.toDF("txn_id", "user_id", "merchant", "amount",
                 "city", "timestamp", "status")


    user_txn_counts = df.groupBy("user_id").agg(F.count("*").alias("txn_count"))

    max_txn = user_txn_counts.agg({"txn_count": "max"}).collect()[0][0]

    top_users = user_txn_counts.filter(col("txn_count") == max_txn).select("user_id").orderBy("user_id")
    tmp = 0
    for row in top_users.collect():
        print(row["user_id"])
        tmp += 1
        if(tmp == 10):
            break

    city_counts = df.groupBy("user_id").agg(F.countDistinct("city").alias("distinct_cities"))
    failed_counts = df.filter(F.col("status") == "FAILED").groupBy("user_id").agg(F.count("*").alias("failed_txns"))
    user_stats = user_txn_counts.join(city_counts, on="user_id", how="left").join(failed_counts, on="user_id", how="left").fillna(0)
    suspicious_users = user_stats.filter((F.col("txn_count") > 5000) | (F.col("distinct_cities") > 10) | (F.col("failed_txns") > 50)).select("user_id").orderBy("user_id")
    print("")
    tmp = 0
    for row in suspicious_users.collect():
        print(row["user_id"])
        tmp += 1
        if(tmp == 10):
            break

    spark.stop()