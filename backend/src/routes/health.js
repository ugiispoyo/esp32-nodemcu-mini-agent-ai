export default async function healthRoutes(app) {
  app.get("/health", async () => {
    return {
      success: true,
      service: "mini-ai-agent",
      status: "online",
      timestamp: new Date().toISOString(),
    };
  });
}
