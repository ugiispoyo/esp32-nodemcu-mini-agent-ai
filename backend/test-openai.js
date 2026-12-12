import "dotenv/config";
import OpenAI from "openai";

async function main() {
  try {
    const client = new OpenAI({
      apiKey: process.env.OPENAI_API_KEY,
      timeout: 30000,
      maxRetries: 0,
    });

    console.log("[OPENAI] Testing connection...");
    console.log("[OPENAI] Model:", process.env.OPENAI_MODEL);

    const response = await client.responses.create({
      model: process.env.OPENAI_MODEL || "gpt-4o-mini",
      input: "Halo, siapa nama kamu?",
      max_output_tokens: 200,
      store: false,
    });

    console.log("[OPENAI] SUCCESS");
    console.log("Status:", response.status);
    console.log("Answer:", response.output_text);
    console.log("Usage:", response.usage);
  } catch (error) {
    console.error("[OPENAI] FAILED");

    console.error({
      name: error.name,
      message: error.message,
      status: error.status,
      code: error.code,
      type: error.type,
    });

    process.exitCode = 1;
  }
}

main();
