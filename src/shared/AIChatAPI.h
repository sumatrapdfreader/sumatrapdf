struct AIChatTabState;
struct CustomAI;

Str AIContextLabel(AIContext mode);
AIContext GetAIContext(AIChatTabState* state);
void SetAIContext(AIChatTabState* state, AIContext mode);
void SetAIPageRange(AIChatTabState* state, Str range);
TempStr AIChatStopLabel(AIChatTabState* state);

#if OS_WIN
TempStr AIChatSavedAPIKeyTemp();
bool AIChatDeleteAPIKey();
#endif
CustomAI AIChatDraftSettings(Str name, Str base, Str model, Str input);
bool AIChatSaveAPISettings(const CustomAI& settings, bool saveKey, Str& error);

AIChatProvider* GetCustomAIProvider();
bool AIChatStartAPI(MainWindow* win, Str input, Str model);
struct AIChatAPIRequest;
AIChatAPIRequest* AIChatNewAPIRequestSync(Str message, Str& error, const CustomAI* draft = nullptr);
bool AIChatRunAPIRequestSync(AIChatAPIRequest* request, Str& text, Str& error);
void AIChatReleaseAPIRequest(AIChatAPIRequest* request);
bool AIChatRunAPISync(Str message, Str& text, Str& error);
void AIChatCancelAPI(AIChatTabState* state);
void AIChatFinishAPI(AIChatTabState* state);
void AIChatResetAPI(AIChatTabState* state);
