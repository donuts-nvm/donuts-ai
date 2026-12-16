# Análise histórica das implementações

## Linha do tempo

| Versão | Evidência | Decisões principais |
|---|---|---|
| 7.4 `e9eebe4` | fork do autor | LoR/LoW, LRU-R, epochs, write/log buffer |
| old `76f98cb` | fork histórico | LoR/LoW e row buffer em uso |
| hybrid `1a5912f` | fork histórico | LRU-R e variantes |
| beta 8.1 `a749219` | diff contra `9ccff91` | reescrita modular, componentes parcialmente desconectados |
| 9.0 atual `c6308965` | este repositório | epochs, replacement, commit NVM e testes |

## Bugs e riscos comprovados

### H-P01: LRU-R com candidato MRU sujo

Bugs históricos em LRU-R/LRUR 7.4/8.1. Evidência por cópia da lógica em `docs/donuts/evidencias/lrur_logica_extraida.cc`. A implementação atual usa candidatos limpos e corrige D1/D2.

### H-P02: victim dirty em variantes

MRU/NMRU/NRU/PLRU/SRRIP podem devolver dirty ou entrar em recursão em estados extremos em código histórico. Não existe na implementação 9.0 atual; a base dirty-aware impede essa situação.

### H-P03: write buffer sem epoch

O write buffer histórico não inicializa corretamente latências, flush duplica entradas e coalescing compara apenas endereço. Não reaproveitar diretamente.

### H-P04: preditor desconectado

O construtor da beta cria entradas e imprime; a política default `low` não corresponde a uma política cache válida; proporção não é integrada ao controller. Substituir por medição real e update no commit.

### H-P05: buffer de log não persistente

O `flush()` histórico limpa o mapa sem escrever no log. Não é banco persistente nem prova recuperação.

### H-P06: enum registrado por reinterpret_cast

A beta registra um enum de 4 bytes como ponteiro de UInt64. Comportamento indefinido; descartar.

### H-P07: EpochManager com mapping incorreto

A versão 8.1 histórica não avança `core_id`, podendo mapear núcleos a domínios errados. O 9.0 atual usa listas contíguas por domínio.

### H-P08: EPOCH_PERSISTED não emitido

Era declarado mas não emitido em versões antigas. O 9.0 atual tem notify/persist and hooks, mas só recebeu PERSIST_REQ no controller.

### H-P09: recuperação ausente

Nenhuma versão examinada demonstra ponteiro persistente, undo, checksum/torn e restauração de contexto no mesmo fluxo end-to-end. Não declarar nenhuma como crash-consistent.

## Soluções reaproveitáveis

- infraestrutura epoch/domínio;
- replacement dirty-aware;
- contadores incrementais por conjunto;
- envio assíncrono por mensagens;
- testes determinísticos com trace.

## Abordagens a substituir

- `LogRowBuffer::flush()` que não persiste dados;
- enum registrado por reinterpret_cast;
- preditor criado com printf/testes;
- port direto de headers antigos;
- varredura de LLC em toda insertion;
- coalescing por endereço sem epoch.

## Lacunas inconclusivas

Persistência de registros, torn/checksum, recovery, contexto, I/O, ondas LoW, dois row buffers, log regions, rule of first modification, EID por bloco na leitura. Estas são `AUTHOR_INPUT` ou ausência de implementação/teste.
