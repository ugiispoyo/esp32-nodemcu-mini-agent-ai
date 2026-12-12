const conversations = new Map();

// ==========================================
// CONFIGURATION
// ==========================================

function getConfig() {
  return {
    enabled: process.env.AI_MEMORY_ENABLED !== "false",

    maxMessages: Math.max(2, Number(process.env.AI_MEMORY_MAX_MESSAGES || 10)),

    ttl: Number(process.env.AI_MEMORY_TTL_MS || 1800000),
  };
}

// ==========================================
// GET CONVERSATION
// ==========================================

export function getConversation(deviceId) {
  const config = getConfig();

  if (!config.enabled) {
    return [];
  }

  const conversation = conversations.get(deviceId);

  if (!conversation) {
    return [];
  }

  if (Date.now() - conversation.updatedAt > config.ttl) {
    conversations.delete(deviceId);

    return [];
  }

  return conversation.messages.slice();
}

// ==========================================
// SAVE CONVERSATION
// ==========================================

export function saveConversation(deviceId, messages) {
  const config = getConfig();

  if (!config.enabled) {
    return;
  }

  conversations.set(deviceId, {
    messages: messages.slice(-config.maxMessages),

    updatedAt: Date.now(),
  });
}

// ==========================================
// ADD CONVERSATION TURN
// ==========================================

export function addConversationTurn({ deviceId, question, answer }) {
  const messages = getConversation(deviceId);

  messages.push({
    role: "user",
    content: question,
  });

  messages.push({
    role: "assistant",
    content: answer,
  });

  saveConversation(deviceId, messages);
}

// ==========================================
// CLEAR MEMORY
// ==========================================

export function clearConversation(deviceId) {
  conversations.delete(deviceId);

  return {
    deviceId,
    cleared: true,
  };
}

// ==========================================
// MEMORY STATUS
// ==========================================

export function getMemoryStatus(deviceId) {
  const messages = getConversation(deviceId);

  return {
    deviceId,

    totalMessages: messages.length,

    messages,
  };
}

// ==========================================
// CLEANUP EXPIRED MEMORY
// ==========================================

setInterval(() => {
  const config = getConfig();

  const now = Date.now();

  for (const [deviceId, conversation] of conversations) {
    if (now - conversation.updatedAt > config.ttl) {
      conversations.delete(deviceId);
    }
  }
}, 60000).unref();
