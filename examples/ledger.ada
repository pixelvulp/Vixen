# ledger.ada — the Archivist's semantics in one page:
# yesterday is not rewritten; amendments name themselves.

fn main() {
    let yesterday = "the year the foxes kept records"
    mut running = 0

    for entry, i in ["boot", "census", "seals"] {
        set running += i + 1
        print("recorded: " + entry)
    }

    if running > 10 {
        print("many records")
    } elif running > 3 {
        print("some records: " + str(running))
    } else {
        print("few records")
    }

    // the contents of yesterday's boxes may be amended;
    // the binding itself is forever
    let box = [1, 2]
    box[0] = 99
    print("box amended: " + str(box[0]))

    print(yesterday)
    print("ledger total: " + str(running))
}
