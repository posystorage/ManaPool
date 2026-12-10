import type { Provider } from './model.ts';
import { platformHosts } from './platforms.ts';
import deepseek from "../providers/deepseek.lua?raw";
import codex from "../providers/codex.lua?raw";
import claude from "../providers/claude.lua?raw";
import antigravity from "../providers/antigravity.lua?raw";
import newapi from "../providers/newapi.lua?raw";
import sub2api from "../providers/sub2api.lua?raw";
import copilot from "../providers/copilot.lua?raw";
import kiro from "../providers/kiro.lua?raw";
import grok from "../providers/grok.lua?raw";
import codebuddy from "../providers/codebuddy.lua?raw";
import zcode from "../providers/zcode.lua?raw";
import trae from "../providers/trae.lua?raw";
import kimiCode from "../providers/kimi-code.lua?raw";
import kimiApi from "../providers/kimi-api.lua?raw";
import glmCodingPlan from "../providers/glm-coding-plan.lua?raw";
import openaiUsage from "../../shared/runtime/openai-usage.lua?raw";

export const scripts: Record<Provider,string> = { deepseek, codex, claude, antigravity, newapi, sub2api, copilot, kiro, grok, codebuddy, 'codebuddy-cn':codebuddy, workbuddy:codebuddy, zcode, trae, 'trae-solo':trae, 'trae-cn':trae, 'trae-solo-cn':trae, 'kimi-code': kimiCode, 'kimi-api': kimiApi, 'glm-coding-plan': glmCodingPlan, 'openai-usage': openaiUsage };

export function defaultHosts(p: Provider): string[] {
  if (platformHosts[p]) return platformHosts[p]!;
  return (
    (
      {
        deepseek: ["api.deepseek.com"],
        codex: ["chatgpt.com", "auth.openai.com"],
        claude: ["api.anthropic.com", "platform.claude.com"],
        antigravity: [
          "daily-cloudcode-pa.googleapis.com",
          "cloudcode-pa.googleapis.com",
          "oauth2.googleapis.com",
        ],
        newapi: [],
        sub2api: [],
        "glm-coding-plan": ["open.bigmodel.cn"],
      } as Record<string, string[]>
    )[p] ?? []
  );
}
