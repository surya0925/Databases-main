const { Kafka } = require("kafkajs");
const {
  KAFKA_BROKER,
  STOCK_DATA_TOPIC,
  INITIAL_STOCK_PRICES,
  JUMP_SIZE,
  TIME_INTERVAL_MS,
} = require("../config");

async function createProducer() {
  // TODO-1: Create and connect a KafkaJS producer, return it
  const kafka = new Kafka({
    clientId: "stock-producer",
    brokers: [KAFKA_BROKER],
  })

  const producer = kafka.producer();
  await producer.connect();
  return producer;
}

function generateNewPrice(currentPrice, jumpSize) {
  // TODO-2: Return a new price using a uniform random walk in [-jumpSize, +jumpSize];
  //         if the result is negative, return the original price unchanged
  let updatedPrice = currentPrice + Math.random() * 2 * jumpSize - jumpSize;
  // console.log(`Generated new price: ${updatedPrice} from current price: ${currentPrice}`);
  return updatedPrice>0 ? updatedPrice : currentPrice;
}

async function runProducer() {
  // TODO-3: Every TIME_INTERVAL_MS, pick a random stock, update its price,
  //         and publish { stock, price } to STOCK_DATA_TOPIC with the timestamp as the message key
  const producer = await createProducer()
  const stocks = ["Google", "Microsoft", "Apple", "Meta"]
  let updatedPrices = {}
  const intervalId = setInterval(async ()=>{
    const randomStock = stocks[Math.floor(Math.random() * stocks.length)]
    if(!updatedPrices[randomStock]){
      updatedPrices[randomStock] = generateNewPrice(INITIAL_STOCK_PRICES[randomStock], JUMP_SIZE[randomStock]);
      await producer.send({
        topic: STOCK_DATA_TOPIC,
        messages: [
          {
            key: Date.now().toString(),
            value: JSON.stringify({
              stock: randomStock,
              price: updatedPrices[randomStock],
            }),
          },
        ],
      });
      // console.log(`Published price for ${randomStock}: ${updatedPrices[randomStock]}`);
    }else{
      updatedPrices[randomStock] = generateNewPrice(updatedPrices[randomStock], JUMP_SIZE[randomStock]);
      await producer.send({
        topic: STOCK_DATA_TOPIC,
        messages: [
          {
            key: Date.now().toString(),
            value: JSON.stringify({
              stock: randomStock,
              price: updatedPrices[randomStock],
            }),
          },
        ],
      });
      // console.log(`Published price for ${randomStock}: ${updatedPrices[randomStock]}`);
    }
  }, TIME_INTERVAL_MS)
}

runProducer().catch(console.error);
